#include "WorldEditor/EditorState.hpp"
#include "RenderCore/CustomUiRenderer.hpp"
#include "AssetPacker/Campaign.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <sstream>
#include <unordered_map>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif

namespace wce::editor {

namespace {

#ifdef _WIN32
std::optional<std::filesystem::path> OpenExternalAssetDialog() {
    wchar_t fileBuf[1024] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"选择要导入的外部资源";
    ofn.lpstrFilter = L"支持的外部资源 (*.glb;*.gltf;*.png;*.jpg;*.jpeg;*.bmp;*.tga;*.ppm;*.wav)\0"
                      L"*.glb;*.gltf;*.png;*.jpg;*.jpeg;*.bmp;*.tga;*.ppm;*.wav\0"
                      L"3D 模型 (*.glb;*.gltf)\0*.glb;*.gltf\0"
                      L"贴图 (*.png;*.jpg;*.jpeg;*.bmp;*.tga;*.ppm)\0*.png;*.jpg;*.jpeg;*.bmp;*.tga;*.ppm\0"
                      L"音频 (*.wav)\0*.wav\0"
                      L"所有文件 (*.*)\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) return std::filesystem::path(fileBuf);
    return std::nullopt;
}
#else
std::optional<std::filesystem::path> OpenExternalAssetDialog() { return std::nullopt; }
#endif

#ifdef _WIN32
std::optional<std::filesystem::path> SaveExternalAssetDialog(const std::string& suggestedName) {
    wchar_t fileBuf[1024] = {};
    std::wstring wname = std::filesystem::path(suggestedName).wstring();
    wcsncpy_s(fileBuf, wname.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"导出外部资源";
    ofn.lpstrFilter = L"所有文件 (*.*)\0*.*\0";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) return std::filesystem::path(fileBuf);
    return std::nullopt;
}
#else
std::optional<std::filesystem::path> SaveExternalAssetDialog(const std::string&) { return std::nullopt; }
#endif

std::string LowerExtension(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

// The canonical import implementation lives at namespace scope below (declared in EditorState.hpp).
int CountMeshAssetReferences(const EditorState& st, const std::string& meshId) {
    int count = 0;
    for (const auto& d : st.project.terrain.doodads()) {
        if (d.kind == meshId) ++count;
    }
    for (const auto* u : st.project.objectDb.listByKind("unit")) {
        auto v = st.project.objectDb.resolveField(u->id, "model_kind");
        if (auto* s = std::get_if<std::string>(&v); s && *s == meshId) ++count;
    }
    return count;
}

} // namespace

namespace {

constexpr float kDegToRadAux = 3.1415926535f / 180.0f;

template <typename T>
void PushVectorEdit(EditorState& st, std::string label, std::vector<T>* vec, const std::vector<T>& before) {
    std::vector<T> after = *vec;
    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(std::move(label),
        [&st, vec, after]() { *vec = after; st.projectDirty = true; },
        [&st, vec, before]() { *vec = before; st.projectDirty = true; }));
    st.projectDirty = true;
}

// Generate prefix + N where N starts past the current count and skips every existing ID.
// Prevents duplicate ids after deletions (size()+1 would collide with a surviving suffix).
template <typename Vec, typename GetId>
std::string MakeUniqueId(const Vec& items, const std::string& prefix, GetId&& getId) {
    for (int suffix = static_cast<int>(items.size()) + 1;; ++suffix) {
        std::string candidate = prefix + std::to_string(suffix);
        bool taken = false;
        for (const auto& item : items) {
            if (getId(item) == candidate) { taken = true; break; }
        }
        if (!taken) return candidate;
    }
}

std::vector<std::string> UnitProtoCandidates(const EditorState& st) {
    std::vector<std::string> out;
    for (const auto* r : st.project.objectDb.listByKind("unit")) out.push_back(r->id);
    for (const auto& w : st.project.waves) if (!w.protoId.empty()) out.push_back(w.protoId);
    for (const auto& c : st.project.creepCamps) if (!c.protoId.empty()) out.push_back(c.protoId);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<std::string> ItemCandidates(const EditorState& st) {
    std::vector<std::string> out;
    for (const auto* r : st.project.objectDb.listByKind("item")) out.push_back(r->id);
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> QuestCandidates(const EditorState& st, const std::string& excludeId = "") {
    std::vector<std::string> out;
    for (const auto& q : st.project.quests) if (q.id != excludeId) out.push_back(q.id);
    return out;
}

std::vector<std::string> RegionCandidates(const EditorState& st) {
    std::vector<std::string> out;
    for (const auto& r : st.project.terrain.regions()) out.push_back(r.id);
    return out;
}

std::vector<std::string> DialogueCandidates(const EditorState& st) {
    std::vector<std::string> out;
    for (const auto& d : st.project.dialogues) out.push_back(d.id);
    return out;
}

std::vector<std::string> FactionCandidates(const EditorState& st) {
    std::vector<std::string> out;
    for (const auto* r : st.project.objectDb.listByKind("faction")) out.push_back(r->id);
    if (out.empty()) out = {"faction.wow.ironforge", "faction.wow.argent_dawn", "faction.wow.scarlet"};
    return out;
}

std::vector<std::string> SoundCandidates(const EditorState& st) {
    std::vector<std::string> out;
    for (const auto* r : st.project.objectDb.listByKind("sound")) out.push_back(r->id);
    return out;
}

// Interactive cinematic timeline: playhead scrub + diamond keyframe timeSec drag, both with single undo commit.
void DrawCinematicTimeline(EditorState& st, CinematicTrackDef& track, const std::vector<CinematicTrackDef>& before) {
    const float availW = std::max(360.0f, ImGui::GetContentRegionAvail().x);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(availW, 112.0f);
    const float padL = 44.0f, padR = 18.0f;
    const float trackW = std::max(80.0f, size.x - padL - padR);
    const float rulerY = origin.y + 14.0f;
    const float laneY = origin.y + 52.0f;

    float maxT = 5.0f;
    for (const auto& kf : track.keyframes) maxT = std::max(maxT, kf.timeSec);
    maxT = std::max(5.0f, maxT * 1.12f + 0.5f);
    const float timeScale = trackW / maxT;

    ImGui::InvisibleButton("##cineTimelineCanvas", size, ImGuiButtonFlags_MouseButtonLeft);
    const bool hovered = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();
    auto xToTime = [&](float x) {
        return std::clamp((x - (origin.x + padL)) / timeScale, 0.0f, maxT);
    };
    auto timeToX = [&](float t) { return origin.x + padL + t * timeScale; };

    static std::string s_dragTrackId;
    static int s_dragKf = -1;
    static bool s_playheadDrag = false;
    static std::vector<CinematicTrackDef> s_before;
    static int s_selectedKf = -1;
    static int s_subDragKf = -1;      // >=0: dragging subtitle block of keyframe
    static bool s_subResize = false;  // true: right-edge resize of subtitleDuration
    static float s_subGrabOffsetT = 0.0f;

    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        s_dragKf = -1;
        s_playheadDrag = false;
        s_subDragKf = -1;
        s_subResize = false;
        float bestDist = 11.0f;
        for (int ki = 0; ki < static_cast<int>(track.keyframes.size()); ++ki) {
            const float dx = std::abs(io.MousePos.x - timeToX(track.keyframes[static_cast<std::size_t>(ki)].timeSec));
            const float dy = std::abs(io.MousePos.y - laneY);
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist < bestDist) { bestDist = dist; s_dragKf = ki; }
        }
        if (s_dragKf >= 0) {
            s_dragTrackId = track.id;
            s_before = before;
            s_selectedKf = s_dragKf;
            st.cinematicPreviewActive = true;
            st.cinematicPreviewScrubbing = true;
            st.cinematicPreviewTrackId = track.id;
            st.cinematicPreviewTime = track.keyframes[static_cast<std::size_t>(s_dragKf)].timeSec;
        } else if (io.MousePos.y >= laneY + 13.0f && io.MousePos.y <= laneY + 34.0f) {
            // Subtitle block lane hit: body drags timeSec, right 8px resizes subtitleDuration.
            for (int ki = 0; ki < static_cast<int>(track.keyframes.size()); ++ki) {
                const auto& kf = track.keyframes[static_cast<std::size_t>(ki)];
                if (kf.subtitle.empty()) continue;
                float endT = maxT;
                for (const auto& other : track.keyframes)
                    if (other.timeSec > kf.timeSec + 0.01f) endT = std::min(endT, other.timeSec);
                if (kf.subtitleDuration > 0.0f) endT = std::min(endT, kf.timeSec + kf.subtitleDuration);
                const float x0 = timeToX(kf.timeSec) - 2.0f;
                const float x1 = std::max(x0 + 8.0f, std::min(timeToX(endT) - 2.0f, origin.x + padL + trackW));
                if (io.MousePos.x >= x0 && io.MousePos.x <= x1) {
                    s_subDragKf = ki;
                    s_subResize = (x1 - io.MousePos.x <= 8.0f);
                    s_subGrabOffsetT = xToTime(io.MousePos.x) - kf.timeSec;
                    s_dragTrackId = track.id;
                    s_before = before;
                    s_selectedKf = ki;
                    st.cinematicPreviewActive = true;
                    st.cinematicPreviewTrackId = track.id;
                    st.cinematicPreviewTime = kf.timeSec;
                    break;
                }
            }
            if (s_subDragKf < 0) {
                s_dragTrackId = track.id;
                s_playheadDrag = true;
                st.cinematicPreviewActive = true;
                st.cinematicPreviewScrubbing = true;
                st.cinematicPreviewTrackId = track.id;
                st.cinematicPreviewTime = xToTime(io.MousePos.x);
            }
        } else if (io.MousePos.x >= origin.x + padL - 8.0f) {
            s_dragTrackId = track.id;
            s_playheadDrag = true;
            st.cinematicPreviewActive = true;
            st.cinematicPreviewScrubbing = true;
            st.cinematicPreviewTrackId = track.id;
            st.cinematicPreviewTime = xToTime(io.MousePos.x);
        }
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && (s_dragKf >= 0 || s_playheadDrag || s_subDragKf >= 0) && s_dragTrackId == track.id) {
        if (s_subDragKf >= 0)
            PushVectorEdit(st, s_subResize ? "调整字幕持续时间" : "拖动字幕所属关键帧时间", &st.project.cinematics, s_before);
        else if (s_dragKf >= 0)
            PushVectorEdit(st, "拖动关键帧时间", &st.project.cinematics, s_before);
        s_dragKf = -1;
        s_playheadDrag = false;
        s_subDragKf = -1;
        s_subResize = false;
    }
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && s_dragTrackId == track.id) {
        if (s_subDragKf >= 0 && s_subDragKf < static_cast<int>(track.keyframes.size())) {
            auto& kf = track.keyframes[static_cast<std::size_t>(s_subDragKf)];
            if (s_subResize) {
                kf.subtitleDuration = std::max(0.2f, std::round((xToTime(io.MousePos.x) - kf.timeSec) * 10.0f) / 10.0f);
            } else {
                kf.timeSec = std::max(0.0f, std::round((xToTime(io.MousePos.x) - s_subGrabOffsetT) * 10.0f) / 10.0f);
                st.cinematicPreviewTime = kf.timeSec;
                SampleCinematicCamera(track, kf.timeSec, st.camera);
            }
            st.projectDirty = true;
        } else if (s_dragKf >= 0 && s_dragKf < static_cast<int>(track.keyframes.size())) {
            auto& kf = track.keyframes[static_cast<std::size_t>(s_dragKf)];
            kf.timeSec = std::round(xToTime(io.MousePos.x) * 10.0f) / 10.0f;
            st.cinematicPreviewTime = kf.timeSec;
            st.projectDirty = true;
            SampleCinematicCamera(track, kf.timeSec, st.camera);
        } else if (s_playheadDrag) {
            st.cinematicPreviewTime = xToTime(io.MousePos.x);
            SampleCinematicCamera(track, st.cinematicPreviewTime, st.camera);
        }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 originBR(origin.x + size.x, origin.y + size.y);
    dl->AddRectFilled(origin, originBR, IM_COL32(24, 28, 38, 255), 5.0f);
    dl->AddRect(origin, originBR, IM_COL32(80, 92, 115, 255), 5.0f);
    dl->AddLine(ImVec2(origin.x + padL, origin.y + 3), ImVec2(origin.x + padL, origin.y + size.y - 3),
                IM_COL32(120, 130, 150, 200));

    const float rawStep = maxT / 12.0f;
    const float niceStep = rawStep < 0.5f ? 0.5f : (rawStep < 1.0f ? 1.0f : (rawStep < 2.0f ? 2.0f :
                          (rawStep < 5.0f ? 5.0f : (rawStep < 10.0f ? 10.0f : 15.0f))));
    for (float t = 0.0f; t <= maxT + 0.001f; t += niceStep) {
        const float x = timeToX(t);
        dl->AddLine(ImVec2(x, rulerY - 8), ImVec2(x, laneY + 10), IM_COL32(90, 100, 120, 140));
        const std::string lbl = std::format("{:.1f}s", t);
        dl->AddText(ImVec2(x - 10.0f, rulerY - 22.0f), IM_COL32(190, 200, 220, 255), lbl.c_str());
    }

    const bool isActiveTrack = st.cinematicPreviewActive && st.cinematicPreviewTrackId == track.id;
    for (int ki = 0; ki < static_cast<int>(track.keyframes.size()); ++ki) {
        const auto& kf = track.keyframes[static_cast<std::size_t>(ki)];
        const float x = timeToX(kf.timeSec);
        const bool sel = (s_selectedKf == ki) || (s_dragKf == ki);
        const ImU32 col = sel ? IM_COL32(255, 214, 64, 255) : IM_COL32(110, 200, 255, 255);
        const ImVec2 p0(x, laneY - 9), p1(x + 8, laneY), p2(x, laneY + 9), p3(x - 8, laneY);
        dl->AddQuadFilled(p0, p1, p2, p3, col);
        dl->AddQuad(p0, p1, p2, p3, IM_COL32(20, 24, 32, 255), 1.5f);
        if (!kf.subtitle.empty()) {
            float nextT = (kf.subtitleDuration > 0.0f) ? (kf.timeSec + kf.subtitleDuration) : maxT;
            for (const auto& other : track.keyframes)
                if (other.timeSec > kf.timeSec + 0.01f) nextT = std::min(nextT, other.timeSec);
            const float bw = std::max(8.0f, (nextT - kf.timeSec) * timeScale - 2.0f);
            dl->AddRectFilled(ImVec2(x - 2, laneY + 14), ImVec2(std::min(x - 2 + bw, origin.x + padL + trackW), laneY + 32),
                              (s_subDragKf == ki) ? IM_COL32(140, 105, 210, 235) : IM_COL32(72, 58, 120, 190), 3.0f);
            dl->AddRectFilled(ImVec2(x + std::max(2.0f, bw - 5.0f), laneY + 15), ImVec2(std::min(x + bw, origin.x + padL + trackW), laneY + 31),
                              IM_COL32(175, 150, 235, 220), 2.0f);
        }
        if (hovered && ImGui::IsMouseHoveringRect(ImVec2(x - 10, laneY - 12), ImVec2(x + 10, laneY + 12))) {
            ImGui::BeginTooltip();
            ImGui::Text("关键帧 #%d  t=%.2fs%s", ki + 1, kf.timeSec, sel ? " (拖动修改 timeSec)" : "");
            ImGui::Text("镜头: (%.1f, %.1f, %.1f) dist=%.1f", kf.cameraTarget.x, kf.cameraTarget.y, kf.cameraTarget.z, kf.distance);
            if (!kf.speaker.empty()) ImGui::Text("说话人: %s", kf.speaker.c_str());
            if (!kf.subtitle.empty()) ImGui::Text("字幕: %s", kf.subtitle.c_str());
            if (!kf.subtitle.empty()) ImGui::TextDisabled("拖字幕块主体移动 timeSec；拖右侧亮边调整字幕时长");
            ImGui::EndTooltip();
        }
    }

    const float pt = isActiveTrack ? st.cinematicPreviewTime
                                   : (track.keyframes.empty() ? 0.0f : track.keyframes.front().timeSec);
    const float px = timeToX(std::clamp(pt, 0.0f, maxT));
    dl->AddLine(ImVec2(px, rulerY - 10), ImVec2(px, origin.y + size.y - 6), IM_COL32(255, 96, 86, 255), 2.0f);
    dl->AddTriangleFilled(ImVec2(px - 6, rulerY - 12), ImVec2(px + 6, rulerY - 12), ImVec2(px, rulerY - 2),
                          IM_COL32(255, 120, 90, 255));
    dl->AddText(ImVec2(origin.x + 5, laneY - 6), IM_COL32(160, 175, 200, 255), "镜头");
    if (hovered && io.MousePos.x >= origin.x + padL - 8.0f)
        dl->AddText(ImVec2(io.MousePos.x + 12, origin.y + 4), IM_COL32(255, 230, 150, 255),
                    std::format("{:.1f}s", xToTime(io.MousePos.x)).c_str());
}

// Interactive layered node-jump flow graph editor for DialogueTreeDef:
// drag to arrange, click to select/highlight form below, link mode to wire branches, + branch from selection.
std::string s_dialogueSelectedNodeId;
bool s_dialogueScrollToSelected = false;

void DrawDialogueGraph(EditorState& st, DialogueTreeDef& d, const std::vector<DialogueTreeDef>& beforeSnapshot) {
    static std::unordered_map<std::string, ImVec2> s_nodeOffsets;
    static bool s_linkMode = false;
    static std::string s_linkFromNodeId;
    static int s_dragNode = -1;
    static ImVec2 s_dragMouseStart{0, 0};
    static ImVec2 s_dragOrigOffset{0, 0};

    const int nCount = static_cast<int>(d.nodes.size());
    if (nCount == 0) { ImGui::TextDisabled("暂无节点，无法绘制流程图"); return; }
    std::unordered_map<std::string, int> idxOf;
    for (int i = 0; i < nCount; ++i) idxOf[d.nodes[static_cast<std::size_t>(i)].id] = i;
    auto findNodeIndex = [&](const std::string& id) -> int {
        if (id.empty()) return -1;
        auto it = idxOf.find(id);
        return it == idxOf.end() ? -1 : it->second;
    };
    auto offsetKey = [&](int idx) {
        const auto& id = d.nodes[static_cast<std::size_t>(idx)].id;
        return d.id + "|" + (id.empty() ? ("#" + std::to_string(idx)) : id);
    };

    int selIdx = findNodeIndex(s_dialogueSelectedNodeId);
    ImGui::BeginDisabled(selIdx < 0);
    if (ImGui::SmallButton("+ 从选中节点新建分支节点")) {
        const int srcIdx = findNodeIndex(s_dialogueSelectedNodeId);
        if (srcIdx >= 0) {
            const std::string newId = MakeUniqueId(d.nodes, "node_", [](const DialogueNodeDef& x) { return x.id; });
            const std::string speaker = d.nodes[static_cast<std::size_t>(srcIdx)].speaker.empty()
                ? d.npcName : d.nodes[static_cast<std::size_t>(srcIdx)].speaker;
            DialogueNodeDef nn;
            nn.id = newId;
            nn.speaker = speaker;
            nn.bodyText = "新的分支对话内容……";
            DialogueChoiceDef ch;
            ch.text = "前往" + newId;
            ch.nextNodeId = newId;
            d.nodes[static_cast<std::size_t>(srcIdx)].choices.push_back(std::move(ch));
            d.nodes.push_back(std::move(nn));
            s_dialogueSelectedNodeId = newId;
            s_dialogueScrollToSelected = true;
            PushVectorEdit(st, "从对话节点新建分支节点", &st.project.dialogues, beforeSnapshot);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton(s_linkMode ? "连线模式: 开 (源→目标)" : "连线模式: 关")) {
        s_linkMode = !s_linkMode;
        s_linkFromNodeId.clear();
        s_dragNode = -1;
    }
    ImGui::SameLine();
    if (!s_linkFromNodeId.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "连线源: %s → 点击目标节点追加跳转（Esc 取消）", s_linkFromNodeId.c_str());
    } else {
        ImGui::TextDisabled("拖拽排版 · 点击节点定位下方属性%s", s_linkMode ? " · 连线模式开启中" : "");
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) s_linkFromNodeId.clear();

    std::vector<int> depth(static_cast<std::size_t>(nCount), -1);
    int startIdx = 0;
    auto sit = idxOf.find(d.startNodeId);
    if (sit != idxOf.end()) startIdx = sit->second;
    std::vector<int> queue{startIdx};
    depth[static_cast<std::size_t>(startIdx)] = 0;
    for (std::size_t qi = 0; qi < queue.size(); ++qi) {
        const int cur = queue[qi];
        for (const auto& ch : d.nodes[static_cast<std::size_t>(cur)].choices) {
            auto it = idxOf.find(ch.nextNodeId);
            if (it == idxOf.end() || depth[static_cast<std::size_t>(it->second)] >= 0) continue;
            depth[static_cast<std::size_t>(it->second)] = depth[static_cast<std::size_t>(cur)] + 1;
            queue.push_back(it->second);
        }
    }
    int maxReachDepth = 0;
    for (int i = 0; i < nCount; ++i) {
        if (depth[static_cast<std::size_t>(i)] >= 0) maxReachDepth = std::max(maxReachDepth, depth[static_cast<std::size_t>(i)]);
    }
    for (int i = 0; i < nCount; ++i) {
        if (depth[static_cast<std::size_t>(i)] < 0) depth[static_cast<std::size_t>(i)] = maxReachDepth + 1;
    }

    std::vector<std::vector<int>> colsByDepth(static_cast<std::size_t>(maxReachDepth + 2));
    for (int i = 0; i < nCount; ++i) colsByDepth[static_cast<std::size_t>(depth[static_cast<std::size_t>(i)])].push_back(i);
    std::vector<ImVec2> nodePos(static_cast<std::size_t>(nCount));
    constexpr float kNodeW = 196.0f, kNodeH = 72.0f, kColStep = 246.0f, kRowStep = 102.0f;
    int maxRows = 1;
    int numCols = 0;
    for (std::size_t c = 0; c < colsByDepth.size(); ++c) {
        const auto& col = colsByDepth[c];
        if (col.empty()) continue;
        numCols = std::max(numCols, static_cast<int>(c) + 1);
        maxRows = std::max(maxRows, static_cast<int>(col.size()));
        for (std::size_t r = 0; r < col.size(); ++r) {
            nodePos[static_cast<std::size_t>(col[r])] = ImVec2(24.0f + static_cast<float>(c) * kColStep,
                                                               20.0f + static_cast<float>(r) * kRowStep);
        }
    }
    const float contentW = std::max(420.0f, numCols * kColStep + 40.0f);
    const float contentH = std::max(180.0f, maxRows * kRowStep + 40.0f);
    const float viewH = std::min(contentH, 380.0f);

    // Apply persistent layout offsets (clamped generously) and compute effective content bounds.
    std::vector<ImVec2> screenOffset(static_cast<std::size_t>(nCount));
    float effW = contentW, effH = contentH;
    for (int i = 0; i < nCount; ++i) {
        const auto& key = offsetKey(i);
        auto it = s_nodeOffsets.find(key);
        const ImVec2 off = (it == s_nodeOffsets.end()) ? ImVec2(0.0f, 0.0f) : it->second;
        nodePos[static_cast<std::size_t>(i)].x += off.x;
        nodePos[static_cast<std::size_t>(i)].y = std::max(8.0f, nodePos[static_cast<std::size_t>(i)].y + off.y);
        effW = std::max(effW, nodePos[static_cast<std::size_t>(i)].x + kNodeW + 60.0f);
        effH = std::max(effH, nodePos[static_cast<std::size_t>(i)].y + kNodeH + 60.0f);
    }

    ImGui::BeginChild("##dlgGraphScroll", ImVec2(0, std::min(effH, 380.0f)), true,
                      ImGuiWindowFlags_AlwaysVerticalScrollbar | ImGuiWindowFlags_AlwaysHorizontalScrollbar);
    ImGui::Dummy(ImVec2(contentW, contentH));
    const ImVec2 base = ImGui::GetItemRectMin();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 canvasEnd(base.x + std::max(effW, contentW), base.y + std::max(effH, contentH));
    dl->AddRectFilled(base, canvasEnd, IM_COL32(22, 25, 34, 255));

    auto hitTestNode = [&](const ImVec2& mp) -> int {
        for (int i = nCount - 1; i >= 0; --i) {
            const auto& np = nodePos[static_cast<std::size_t>(i)];
            const ImVec2 p0(base.x + np.x, base.y + np.y);
            if (mp.x >= p0.x && mp.x <= p0.x + kNodeW && mp.y >= p0.y && mp.y <= p0.y + kNodeH) return i;
        }
        return -1;
    };
    ImGuiIO& io = ImGui::GetIO();
    const bool canvasHovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(base, canvasEnd);
    if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const int hit = hitTestNode(io.MousePos);
        if (s_linkMode) {
            if (hit >= 0) {
                const std::string clickedId = d.nodes[static_cast<std::size_t>(hit)].id;
                if (s_linkFromNodeId.empty()) {
                    s_linkFromNodeId = clickedId;
                    s_dialogueSelectedNodeId = clickedId;
                } else if (s_linkFromNodeId == clickedId) {
                    s_linkFromNodeId.clear();
                } else {
                    const int srcIdx = findNodeIndex(s_linkFromNodeId);
                    if (srcIdx >= 0 && !clickedId.empty()) {
                        DialogueChoiceDef ch;
                        ch.text = "前往" + clickedId;
                        ch.nextNodeId = clickedId;
                        d.nodes[static_cast<std::size_t>(srcIdx)].choices.push_back(std::move(ch));
                        PushVectorEdit(st, "对话流程图连线", &st.project.dialogues, beforeSnapshot);
                    }
                    s_dialogueSelectedNodeId = clickedId;
                    s_linkFromNodeId.clear();
                }
            }
        } else {
            s_dialogueSelectedNodeId = (hit >= 0) ? d.nodes[static_cast<std::size_t>(hit)].id : std::string();
            if (hit >= 0) {
                s_dragNode = hit;
                s_dragMouseStart = io.MousePos;
                const auto it = s_nodeOffsets.find(offsetKey(hit));
                s_dragOrigOffset = (it == s_nodeOffsets.end()) ? ImVec2(0.0f, 0.0f) : it->second;
                s_dialogueScrollToSelected = true;
            }
        }
    }
    if (s_dragNode >= 0) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            s_dragNode = -1;
        } else if (s_dragNode < static_cast<int>(d.nodes.size())) {
            ImVec2 off(s_dragOrigOffset.x + (io.MousePos.x - s_dragMouseStart.x),
                       s_dragOrigOffset.y + (io.MousePos.y - s_dragMouseStart.y));
            const auto& np0 = nodePos[static_cast<std::size_t>(s_dragNode)];
            s_nodeOffsets[offsetKey(s_dragNode)] = off;
            (void)np0;
            nodePos[static_cast<std::size_t>(s_dragNode)].x += (io.MousePos.x - s_dragMouseStart.x);
            nodePos[static_cast<std::size_t>(s_dragNode)].y += (io.MousePos.y - s_dragMouseStart.y);
        }
    }

    auto drawArrow = [&](ImVec2 a, ImVec2 b, ImU32 col, const std::string& label, ImVec2 labelPos) {
        const float dx = b.x - a.x;
        ImVec2 c1, c2;
        if (dx > 24.0f) {
            c1 = ImVec2(a.x + std::max(32.0f, dx * 0.45f), a.y);
            c2 = ImVec2(b.x - std::max(32.0f, dx * 0.45f), b.y);
        } else {
            c1 = ImVec2(a.x + 46.0f, a.y + 62.0f);
            c2 = ImVec2(b.x - 46.0f, b.y + 62.0f);
        }
        const int segs = 24;
        ImVec2 prev = a;
        for (int s = 1; s <= segs; ++s) {
            const float t = static_cast<float>(s) / segs;
            const float u = 1.0f - t;
            const float w0 = u * u * u, w1 = 3.0f * u * u * t, w2 = 3.0f * u * t * t, w3 = t * t * t;
            const ImVec2 p(a.x * w0 + c1.x * w1 + c2.x * w2 + b.x * w3,
                           a.y * w0 + c1.y * w1 + c2.y * w2 + b.y * w3);
            dl->AddLine(prev, p, col, 1.8f);
            prev = p;
        }
        float dirX = b.x - c2.x, dirY = b.y - c2.y;
        const float len = std::sqrt(dirX * dirX + dirY * dirY);
        if (len > 0.01f) {
            dirX /= len; dirY /= len;
            const float px = -dirY, py = dirX;
            dl->AddTriangleFilled(b,
                                  ImVec2(b.x - dirX * 10.0f + px * 5.0f, b.y - dirY * 10.0f + py * 5.0f),
                                  ImVec2(b.x - dirX * 10.0f - px * 5.0f, b.y - dirY * 10.0f - py * 5.0f), col);
        }
        if (!label.empty()) {
            const ImVec2 ts = ImGui::CalcTextSize(label.c_str());
            dl->AddRectFilled(ImVec2(labelPos.x - 3, labelPos.y - 2),
                              ImVec2(labelPos.x + ts.x + 3, labelPos.y + ts.y + 2), IM_COL32(30, 34, 48, 235), 3.0f);
            dl->AddText(labelPos, IM_COL32(245, 224, 150, 255), label.c_str());
        }
    };

    for (int i = 0; i < nCount; ++i) {
        const auto& n = d.nodes[static_cast<std::size_t>(i)];
        const ImVec2 p0 = ImVec2(base.x + nodePos[static_cast<std::size_t>(i)].x, base.y + nodePos[static_cast<std::size_t>(i)].y);
        for (std::size_t ci = 0; ci < n.choices.size(); ++ci) {
            const auto& ch = n.choices[ci];
            std::string tags;
            if (!ch.grantQuestId.empty()) tags += "[!]";
            if (!ch.completeQuestId.empty()) tags += ch.reqQuestCompleted ? "[?✓]" : "[?]";
            if (ch.rewardGold != 0 || !ch.giveItemId.empty()) tags += "[金]";
            std::string lbl = tags;
            if (!ch.text.empty()) lbl += " " + ch.text.substr(0, 14);
            auto it = idxOf.find(ch.nextNodeId);
            if (it == idxOf.end()) {
                const ImVec2 a(p0.x + 36.0f + static_cast<float>(ci % 4) * 32.0f, p0.y + kNodeH);
                drawArrow(a, ImVec2(a.x, a.y + 20.0f), IM_COL32(140, 140, 150, 170), lbl, ImVec2(a.x - 10, a.y + 1));
            } else {
                const auto& np = nodePos[static_cast<std::size_t>(it->second)];
                const ImVec2 q0(base.x + np.x, base.y + np.y);
                const ImVec2 a(p0.x + kNodeW, p0.y + kNodeH * 0.5f);
                const ImVec2 b(q0.x, q0.y + kNodeH * 0.5f);
                const ImVec2 mid((a.x + b.x) * 0.5f - 18.0f, (a.y + b.y) * 0.5f - 24.0f);
                const ImU32 col = (!ch.grantQuestId.empty() || !ch.completeQuestId.empty())
                    ? IM_COL32(240, 196, 70, 230) : IM_COL32(105, 170, 235, 220);
                drawArrow(a, b, col, lbl, mid);
            }
        }
    }

    for (int i = 0; i < nCount; ++i) {
        const auto& n = d.nodes[static_cast<std::size_t>(i)];
        const ImVec2 p0(base.x + nodePos[static_cast<std::size_t>(i)].x, base.y + nodePos[static_cast<std::size_t>(i)].y);
        const ImVec2 p1(p0.x + kNodeW, p0.y + kNodeH);
        const bool isStart = (n.id == d.startNodeId);
        const bool isSel = !n.id.empty() && n.id == s_dialogueSelectedNodeId;
        const bool isLinkSrc = !n.id.empty() && n.id == s_linkFromNodeId;
        dl->AddRectFilled(p0, p1, isStart ? IM_COL32(42, 68, 52, 255) : IM_COL32(42, 50, 70, 255), 5.0f);
        dl->AddRect(p0, p1, isStart ? IM_COL32(90, 225, 130, 255) : IM_COL32(100, 135, 190, 255), 5.0f, 0, isStart ? 2.0f : 1.2f);
        if (isSel || isLinkSrc) {
            dl->AddRect(ImVec2(p0.x - 2.0f, p0.y - 2.0f), ImVec2(p1.x + 2.0f, p1.y + 2.0f),
                        isLinkSrc ? IM_COL32(255, 220, 50, 255) : IM_COL32(255, 226, 96, 245), 5.0f, 0, 2.5f);
        }
        const std::string title = (isStart ? "▶ 起始 | " : "") + n.id;
        dl->AddText(ImVec2(p0.x + 7, p0.y + 5), isStart ? IM_COL32(140, 255, 170, 255) : IM_COL32(200, 222, 255, 255), title.c_str());
        std::string body = n.speaker.empty() ? "" : (n.speaker + ": ");
        body += n.bodyText;
        if (body.size() > 24) body = body.substr(0, 24) + "...";
        dl->AddText(ImVec2(p0.x + 7, p0.y + 24), IM_COL32(210, 212, 220, 255), body.c_str());
        dl->AddText(ImVec2(p0.x + 7, p0.y + 48), IM_COL32(165, 175, 195, 255),
                    std::format("{} 个选项分支", n.choices.size()).c_str());
        if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p0, p1)) {
            ImGui::BeginTooltip();
            ImGui::TextColored({0.6f, 0.9f, 1.0f, 1.0f}, "%s (%s)%s", n.id.c_str(), n.speaker.c_str(),
                               s_linkMode ? " [连线模式：点击选择/连接]" : " [按住拖动排版，点击选中]");
            ImGui::TextWrapped("%s", n.bodyText.c_str());
            ImGui::EndTooltip();
        }
    }
    ImGui::EndChild();
}

} // namespace

// Import one external asset into the live editor libraries, optionally recording it for .wmap packing.
std::string ImportExternalAsset(EditorState& st, const std::filesystem::path& path, bool recordForPack) {
    const std::string ext = LowerExtension(path);
    const std::string virtualPath = "imported/" + path.filename().string();
    std::string err;
    auto record = [&]() {
        if (!recordForPack) return;
        const auto before = st.project.importedAssets;
        bool changed = false;
        for (auto& ia : st.project.importedAssets) {
            if (ia.virtualPath == virtualPath) {
                if (ia.hostPath != path.string()) { ia.hostPath = path.string(); changed = true; }
                if (changed) PushVectorEdit(st, "导入外部资源 " + virtualPath, &st.project.importedAssets, before);
                return;
            }
        }
        st.project.importedAssets.push_back({virtualPath, path.string(), ext});
        PushVectorEdit(st, "导入外部资源 " + virtualPath, &st.project.importedAssets, before);
    };

    if (ext == ".glb" || ext == ".gltf") {
        ImportedMesh mesh;
        if (!st.assets.importGltfMesh(path, mesh, &err)) return "模型导入失败: " + err;
        st.renderer.uploadCustomMesh(mesh.id, mesh);
        st.placeDoodadProto.clear();
        st.placeDoodadKind = mesh.id;
        record();
        return std::format("已导入外部模型 {} ({} 顶点)", mesh.id, mesh.vertices.size());
    }
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga" || ext == ".ppm") {
        ImportedTexture tex;
        if (!st.assets.importTexture(path, tex, &err)) return "贴图导入失败: " + err;
        record();
        return std::format("已导入外部贴图 {} ({}x{})", tex.id, tex.width, tex.height);
    }
    if (ext == ".wav") {
        const std::string clipId = "custom." + path.stem().string();
        if (!st.audio.loadWavClip(clipId, path, &err)) return "音频导入失败: " + err;
        record();
        return "已导入外部音频 " + clipId;
    }
    return "不支持的外部资源格式: " + ext;
}

void DrawStoryUiAndAssetsWindow(EditorState& st) {
    static std::string s_pieSaveDlgTitle;
    static std::string s_pieSaveDlgBody;
    static bool s_pieOpenSaveDlg = false;
    if (!ImGui::Begin(kWinStoryUi)) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabBar("StoryUiAssetTabs")) {
        auto storyTabFlags = [&](int idx) -> ImGuiTabItemFlags {
            if (st.requestedStoryUiTab == idx) { st.requestedStoryUiTab = -1; return ImGuiTabItemFlags_SetSelected; }
            return 0;
        };
        // 1. Quests
        if (ImGui::BeginTabItem("任务日志", nullptr, storyTabFlags(0))) {
            if (ImGui::Button("+ 新建主线任务")) {
                auto before = st.project.quests;
                QuestDef q;
                q.id = MakeUniqueId(st.project.quests, "quest.custom_", [](const QuestDef& x) { return x.id; });
                q.title = "新任务 " + std::to_string(st.project.quests.size() + 1);
                q.description = "在地图中完成目标以领取金币与经验奖励。";
                q.objectives.push_back({"完成关键目标", 0, 3, false});
                st.project.quests.push_back(std::move(q));
                PushVectorEdit(st, "新建任务", &st.project.quests, before);
            }
            ImGui::SameLine();
            if (ImGui::Button("+ 新建支线任务")) {
                auto before = st.project.quests;
                QuestDef q;
                q.id = MakeUniqueId(st.project.quests, "quest.side_", [](const QuestDef& x) { return x.id; });
                q.title = "支线任务 " + std::to_string(st.project.quests.size() + 1);
                q.description = "可选的支线目标。";
                q.primary = false;
                q.objectives.push_back({"可选目标", 0, 1, false});
                st.project.quests.push_back(std::move(q));
                PushVectorEdit(st, "新建支线任务", &st.project.quests, before);
            }
            ImGui::Separator();
            if (st.project.quests.empty()) ImGui::TextDisabled("暂无任务，点击上方按钮新建");
            static int editingQuest = -1;
            static std::vector<QuestDef> questEditBefore;
            for (int qi = 0; qi < static_cast<int>(st.project.quests.size()); ++qi) {
                auto& q = st.project.quests[static_cast<std::size_t>(qi)];
                auto questsBefore = st.project.quests;
                bool questDeact = false;
                auto trackQ = [&]() {
                    if (ImGui::IsItemActivated() && editingQuest != qi) {
                        editingQuest = qi;
                        questEditBefore = questsBefore;
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) questDeact = true;
                };
                ImGui::PushID(qi);
                if (ImGui::TreeNodeEx(std::format("[{}] {}", q.primary ? "主线" : "支线", q.title).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (EditorInputStdString("标题", q.title)) { st.projectDirty = true; } trackQ();
                    if (EditorInputStdString("任务 ID", q.id)) { st.projectDirty = true; } trackQ();
                    if (EditorInputStdStringMultiline("任务描述", q.description, ImVec2(360, 44))) { st.projectDirty = true; } trackQ();
                    if (ImGui::Checkbox("主线任务", &q.primary)) st.projectDirty = true; trackQ();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(90);
                    if (ImGui::InputInt("奖励金币", &q.rewardGold)) st.projectDirty = true; trackQ();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(90);
                    if (ImGui::InputInt("奖励经验", &q.rewardExp)) {
                        if (q.rewardExp < 0) q.rewardExp = 0;
                        st.projectDirty = true;
                    } trackQ();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(80);
                    if (ImGui::InputInt("需求等级", &q.reqLevel)) {
                        if (q.reqLevel < 0) q.reqLevel = 0;
                        st.projectDirty = true;
                    } trackQ();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(80);
                    if (ImGui::InputInt("奖励技能点", &q.rewardSkillPoints)) {
                        if (q.rewardSkillPoints < 0) q.rewardSkillPoints = 0;
                        st.projectDirty = true;
                    } trackQ();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(80);
                    if (ImGui::InputInt("奖励天赋点", &q.rewardTalentPoints)) {
                        if (q.rewardTalentPoints < 0) q.rewardTalentPoints = 0;
                        st.projectDirty = true;
                    } trackQ();
                    if (DrawRefCombo(st, "奖励声望阵营", q.rewardRepFaction, FactionCandidates(st), 220.0f))
                        PushVectorEdit(st, "修改奖励声望阵营", &st.project.quests, questsBefore);
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(80);
                    if (ImGui::InputInt("奖励声望", &q.rewardRepAmount)) {
                        if (q.rewardRepAmount < 0) q.rewardRepAmount = 0;
                        st.projectDirty = true;
                    } trackQ();

                    ImGui::SameLine();
                    if (DrawRefCombo(st, "前置任务", q.prereqQuestId, QuestCandidates(st, q.id), 200.0f))
                        PushVectorEdit(st, "修改前置任务", &st.project.quests, questsBefore);
                    ImGui::SameLine();
                    if (ImGui::Checkbox("可重复接取", &q.repeatable)) st.projectDirty = true; trackQ();
                    ImGui::SameLine();
                    if (ImGui::Checkbox("需NPC交付", &q.requireTurnIn)) st.projectDirty = true; trackQ();
                    ImGui::SameLine();
                    if (ImGui::Checkbox("初始已接取", &q.discovered)) st.projectDirty = true; trackQ();

                    ImGui::TextColored({0.85f, 0.72f, 1.0f, 1.0f}, "奖励物品 (%zu)", q.rewardItems.size());
                    for (std::size_t ri = 0; ri < q.rewardItems.size(); ++ri) {
                        auto& rw = q.rewardItems[ri];
                        ImGui::PushID(static_cast<int>(ri) + 900);
                        if (DrawRefCombo(st, "奖励物品", rw.itemId, ItemCandidates(st), 260.0f, "(选择物品)"))
                            PushVectorEdit(st, "修改任务奖励物品", &st.project.quests, questsBefore);
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(70);
                        if (ImGui::InputInt("数量", &rw.count)) {
                            if (rw.count < 1) rw.count = 1;
                            st.projectDirty = true;
                        } trackQ();
                        ImGui::SameLine();
                        if (ImGui::SmallButton("删除奖励物品")) {
                            q.rewardItems.erase(q.rewardItems.begin() + static_cast<std::ptrdiff_t>(ri));
                            PushVectorEdit(st, "删除任务奖励物品", &st.project.quests, questsBefore);
                            ImGui::PopID();
                            break;
                        }
                        ImGui::PopID();
                    }
                    if (ImGui::SmallButton("+ 添加奖励物品")) {
                        q.rewardItems.push_back({"item.base.potion_hp", 1});
                        PushVectorEdit(st, "添加任务奖励物品", &st.project.quests, questsBefore);
                    }

                    ImGui::TextColored({0.55f, 0.9f, 1.0f, 1.0f}, "任务目标 (%zu)", q.objectives.size());
                    for (std::size_t oi = 0; oi < q.objectives.size(); ++oi) {
                        auto& obj = q.objectives[oi];
                        ImGui::PushID(static_cast<int>(oi) + 500);
                        ImGui::SetNextItemWidth(300);
                        if (EditorInputStdString("目标描述", obj.description)) { st.projectDirty = true; } trackQ();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(70);
                        if (ImGui::InputInt("当前", &obj.current)) { obj.current = std::max(0, obj.current); st.projectDirty = true; } trackQ();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(70);
                        if (ImGui::InputInt("目标", &obj.target)) { obj.target = std::max(1, obj.target); st.projectDirty = true; } trackQ();
                        ImGui::SameLine();
                        if (ImGui::Checkbox("已完成", &obj.completed)) st.projectDirty = true; trackQ();
                        const char* kindLabels[] = {"手动(脚本)", "击杀目标", "收集物品", "进入区域", "对话NPC"};
                        int kindIdx = static_cast<int>(obj.type);
                        ImGui::SetNextItemWidth(120);
                        if (ImGui::Combo("推进方式", &kindIdx, kindLabels, 5)) {
                            obj.type = static_cast<QuestObjectiveType>(kindIdx);
                            st.projectDirty = true;
                        } trackQ();
                        ImGui::SameLine();
                        bool targetPicked = false;
                        switch (obj.type) {
                            case QuestObjectiveType::Kill:
                                targetPicked = DrawRefCombo(st, "目标单位", obj.targetId, UnitProtoCandidates(st), 220.0f, "(选择单位)");
                                break;
                            case QuestObjectiveType::Collect:
                                targetPicked = DrawRefCombo(st, "目标物品", obj.targetId, ItemCandidates(st), 220.0f, "(选择物品)");
                                break;
                            case QuestObjectiveType::VisitRegion:
                                targetPicked = DrawRefCombo(st, "目标区域", obj.targetId, RegionCandidates(st), 220.0f, "(选择区域)");
                                break;
                            case QuestObjectiveType::TalkTo:
                                targetPicked = DrawRefCombo(st, "对话树", obj.targetId, DialogueCandidates(st), 220.0f, "(选择对话)");
                                break;
                            default: {
                                ImGui::SetNextItemWidth(180);
                                if (EditorInputStdString("目标标识##manualTarget", obj.targetId)) {
                                    st.projectDirty = true;
                                }
                                trackQ();
                                break;
                            }
                        }
                        if (targetPicked)
                            PushVectorEdit(st, "修改任务目标ID", &st.project.quests, questsBefore);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("删除目标")) {
                            q.objectives.erase(q.objectives.begin() + static_cast<std::ptrdiff_t>(oi));
                            PushVectorEdit(st, "删除任务目标", &st.project.quests, questsBefore);
                            ImGui::PopID();
                            break;
                        }
                        ImGui::PopID();
                    }
                    if (ImGui::SmallButton("+ 添加任务目标")) {
                        q.objectives.push_back({"新目标", 0, 1, false});
                        PushVectorEdit(st, "添加任务目标", &st.project.quests, questsBefore);
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删除任务")) {
                        st.project.quests.erase(st.project.quests.begin() + qi);
                        PushVectorEdit(st, "删除任务", &st.project.quests, questsBefore);
                        ImGui::TreePop(); ImGui::PopID(); break;
                    }
                    if (questDeact) {
                        PushVectorEdit(st, "修改任务 " + q.id, &st.project.quests, questEditBefore);
                        editingQuest = -1;
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }

        // 2. Cinematics
        if (ImGui::BeginTabItem("剧情镜头", nullptr, storyTabFlags(1))) {
            auto addTrack = [&]() {
                auto before = st.project.cinematics;
                CinematicTrackDef tr;
                tr.id = MakeUniqueId(st.project.cinematics, "cin_track_", [](const CinematicTrackDef& x) { return x.id; });
                tr.name = "剧情轨道 " + std::to_string(st.project.cinematics.size() + 1);
                st.project.cinematics.push_back(std::move(tr));
                PushVectorEdit(st, "新建剧情轨道", &st.project.cinematics, before);
            };
            if (ImGui::Button("+ 新建剧情轨道")) addTrack();
            ImGui::SameLine();
            if (ImGui::Button("+ 追加当前视角到首轨")) {
                if (st.project.cinematics.empty()) {
                    auto before = st.project.cinematics;
                    st.project.cinematics.push_back({"cin_intro", "开场过场剧情", {}});
                    PushVectorEdit(st, "新建开场剧情轨道", &st.project.cinematics, before);
                }
                auto before = st.project.cinematics;
                auto& tr = st.project.cinematics.front();
                float nextT = tr.keyframes.empty() ? 0.0f : (tr.keyframes.back().timeSec + 3.0f);
                tr.keyframes.push_back({nextT, st.camera.target, st.camera.distance, st.camera.yawRad, st.camera.pitchRad, "指挥官", "新的剧情对话字幕..."});
                PushVectorEdit(st, "追加关键帧", &st.project.cinematics, before);
            }
            ImGui::Separator();
            if (st.project.cinematics.empty()) ImGui::TextDisabled("暂无剧情轨道");
            static int cinEditingTrack = -1;
            static std::vector<CinematicTrackDef> cinEditBefore;
            for (int ci = 0; ci < static_cast<int>(st.project.cinematics.size()); ++ci) {
                auto& c = st.project.cinematics[static_cast<std::size_t>(ci)];
                auto cinsBefore = st.project.cinematics;
                bool cinDeact = false;
                auto trackCin = [&]() {
                    if (ImGui::IsItemActivated() && cinEditingTrack != ci) { cinEditingTrack = ci; cinEditBefore = cinsBefore; }
                    if (ImGui::IsItemDeactivatedAfterEdit()) cinDeact = true;
                };
                ImGui::PushID(21000 + ci);
                if (ImGui::TreeNodeEx(std::format("{} [{}] ({} 帧)", c.name, c.id, c.keyframes.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (EditorInputStdString("轨道名称", c.name)) { st.projectDirty = true; } trackCin();
                    if (EditorInputStdString("轨道 ID", c.id)) { st.projectDirty = true; } trackCin();
                    if (st.pieRunning && st.pieSim) {
                        ImGui::SameLine();
                        if (ImGui::SmallButton("▶ 试播此轨")) st.pieSim->playCinematic(c.id);
                    } else {
                        ImGui::SameLine();
                        const bool thisActive = st.cinematicPreviewActive && st.cinematicPreviewTrackId == c.id;
                        if (ImGui::SmallButton(thisActive && !st.cinematicPreviewScrubbing ? "暂停预览" : "▶ 编辑器预览")) {
                            if (thisActive && !st.cinematicPreviewScrubbing) {
                                st.cinematicPreviewScrubbing = true;
                            } else {
                                const bool restart = !thisActive || (c.keyframes.size() >= 2 &&
                                    st.cinematicPreviewTime >= c.keyframes.back().timeSec);
                                st.cinematicPreviewActive = true;
                                st.cinematicPreviewScrubbing = false;
                                st.cinematicPreviewTrackId = c.id;
                                if (restart) st.cinematicPreviewTime = c.keyframes.empty() ? 0.0f : c.keyframes.front().timeSec;
                            }
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("■ 停止预览")) {
                            st.cinematicPreviewActive = false;
                            st.cinematicPreviewScrubbing = false;
                        }
                    }
                    if (!c.keyframes.empty()) {
                        float endT = 0.0f;
                        for (const auto& kf : c.keyframes) endT = std::max(endT, kf.timeSec);
                        endT = std::max(1.0f, endT);
                        if (!st.cinematicPreviewActive || st.cinematicPreviewTrackId != c.id) {
                            // Keep local preview time in sync even when preview is not currently active.
                            ImGui::SetNextItemWidth(200);
                            if (ImGui::SliderFloat("播放头位置", &st.cinematicPreviewTime, 0.0f, endT, "%.2fs")) {
                                st.cinematicPreviewActive = true;
                                st.cinematicPreviewScrubbing = true;
                                st.cinematicPreviewTrackId = c.id;
                                SampleCinematicCamera(c, st.cinematicPreviewTime, st.camera);
                            }
                        } else {
                            ImGui::SetNextItemWidth(200);
                            if (ImGui::SliderFloat("播放头位置", &st.cinematicPreviewTime, 0.0f, endT, "%.2fs")) {
                                st.cinematicPreviewScrubbing = true;
                                SampleCinematicCamera(c, st.cinematicPreviewTime, st.camera);
                            }
                            ImGui::SameLine();
                            ImGui::TextDisabled(st.cinematicPreviewScrubbing ? "(驻留预览)" : "(播放中)");
                        }
                        DrawCinematicTimeline(st, c, cinsBefore);
                    }
                    if (ImGui::SmallButton("+ 捕获当前镜头为关键帧")) {
                        float nextT = c.keyframes.empty() ? 0.0f : (c.keyframes.back().timeSec + 3.0f);
                        c.keyframes.push_back({nextT, st.camera.target, st.camera.distance, st.camera.yawRad, st.camera.pitchRad, "旁白", ""});
                        PushVectorEdit(st, "捕获关键帧", &st.project.cinematics, cinsBefore);
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删除轨道")) {
                        st.project.cinematics.erase(st.project.cinematics.begin() + ci);
                        PushVectorEdit(st, "删除剧情轨道", &st.project.cinematics, cinsBefore);
                        ImGui::TreePop(); ImGui::PopID(); break;
                    }
                    for (int ki = 0; ki < static_cast<int>(c.keyframes.size()); ++ki) {
                        auto& kf = c.keyframes[static_cast<std::size_t>(ki)];
                        ImGui::PushID(ki + 300);
                        ImGui::Separator();
                        ImGui::SetNextItemWidth(80);
                        if (ImGui::DragFloat("时间 t", &kf.timeSec, 0.1f, 0.0f, 600.0f, "%.1fs")) st.projectDirty = true; trackCin();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(150);
                        if (ImGui::DragFloat3("镜头目标", &kf.cameraTarget.x, 0.1f)) st.projectDirty = true; trackCin();
                        ImGui::SameLine();
                        if (ImGui::SmallButton("定位")) {
                            CameraPreset cp{"kf", "kf", kf.cameraTarget, kf.distance, kf.yaw, kf.pitch, 0.45f, 0};
                            st.smoothJumpToCamera(cp);
                        }
                        ImGui::SetNextItemWidth(80);
                        if (ImGui::DragFloat("距离", &kf.distance, 0.2f, 3.0f, 120.0f, "%.1f")) st.projectDirty = true; trackCin();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(80);
                        if (ImGui::DragFloat("偏航", &kf.yaw, 0.02f, -3.2f, 3.2f, "%.2f")) st.projectDirty = true; trackCin();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(80);
                        if (ImGui::DragFloat("俯仰", &kf.pitch, 0.02f, 0.1f, 1.55f, "%.2f")) st.projectDirty = true; trackCin();
                        ImGui::SetNextItemWidth(140);
                        if (EditorInputStdString("说话人", kf.speaker)) { st.projectDirty = true; } trackCin();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(300);
                        if (EditorInputStdString("字幕", kf.subtitle)) { st.projectDirty = true; } trackCin();
                        ImGui::SameLine();
                        if (ImGui::SmallButton("删除帧")) {
                            c.keyframes.erase(c.keyframes.begin() + ki);
                            PushVectorEdit(st, "删除关键帧", &st.project.cinematics, cinsBefore);
                            ImGui::PopID(); break;
                        }
                        ImGui::SetNextItemWidth(110);
                        if (ImGui::SliderFloat("FOV (°)", &kf.fovDeg, 0.0f, 120.0f, kf.fovDeg <= 0.01f ? "继承默认(0)" : "%.0f°")) st.projectDirty = true; trackCin();
                        ImGui::SameLine();
                        if (ImGui::SmallButton("清除FOV")) { kf.fovDeg = 0.0f; PushVectorEdit(st, "清除关键帧 FOV", &st.project.cinematics, cinsBefore); }
                        HelpTooltip("<= 0 不覆盖默认镜头 FOV；15~120 之间为本关键帧指定视野角");
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(95);
                        if (ImGui::SliderFloat("横滚(°)", &kf.rollDeg, -45.0f, 45.0f, "%.1f°")) st.projectDirty = true; trackCin();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(130);
                        int easeIdx = (kf.easeMode < 0.5f) ? 0 : (kf.easeMode < 1.5f ? 1 : 2);
                        const char* easeNames[] = {"线性过渡", "平滑过渡 (SmoothStep)", "三次缓入缓出"};
                        if (ImGui::Combo("缓动", &easeIdx, easeNames, 3)) {
                            kf.easeMode = static_cast<float>(easeIdx);
                            st.projectDirty = true;
                        } trackCin();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(110);
                        if (ImGui::DragFloat("字幕时长(s)", &kf.subtitleDuration, 0.1f, 0.0f, 120.0f, kf.subtitleDuration <= 0.01f ? "0(至下一帧)" : "%.1fs")) st.projectDirty = true; trackCin();
                        ImGui::PopID();
                    }
                    if (cinDeact) {
                        PushVectorEdit(st, "修改剧情轨道 " + c.id, &st.project.cinematics, cinEditBefore);
                        cinEditingTrack = -1;
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }

        // 3. Custom HUD/UI Canvas Editor (16:9 Interactive WYSIWYG Canvas + Alignment Toolbar)
        if (ImGui::BeginTabItem("自定义UI画布", nullptr, storyTabFlags(2))) {
            auto addWidget = [&](const char* kind, const char* text) {
                auto before = st.project.customUiWidgets;
                CustomUiWidgetDef w;
                w.id = MakeUniqueId(st.project.customUiWidgets, std::string("ui.") + kind + "_",
                                    [](const CustomUiWidgetDef& x) { return x.id; });
                w.kind = kind;
                w.text = text;
                w.normX = 0.38f; w.normY = 0.12f; w.normW = 0.24f; w.normH = 0.065f;
                st.project.customUiWidgets.push_back(std::move(w));
                st.selectedCustomUiIdx = static_cast<int>(st.project.customUiWidgets.size()) - 1;
                PushVectorEdit(st, "新增 UI 控件", &st.project.customUiWidgets, before);
            };
            if (ImGui::Button("+ 面板")) addWidget("panel", "自定义战况提示条");
            ImGui::SameLine(); if (ImGui::Button("+ 文本")) addWidget("text", "新的 HUD 文本");
            ImGui::SameLine(); if (ImGui::Button("+ 进度条")) addWidget("bar", "BOSS 血量");
            ImGui::SameLine(); if (ImGui::Button("+ 按钮")) addWidget("button", "点击交互");
            ImGui::SameLine(); if (ImGui::Button("+ 图标")) addWidget("icon", "");
            ImGui::SameLine(); if (ImGui::Button("+ 图标")) addWidget("icon", "");
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::Checkbox("网格", &st.uiCanvasShowGrid);
            ImGui::SameLine();
            ImGui::Checkbox("吸附", &st.uiCanvasSnapGrid);
            HelpTooltip("拖拽移动或缩放控件时自动吸附到规范化网格步长");
            if (st.uiCanvasSnapGrid) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(68.0f);
                ImGui::DragFloat("##UiGridStep", &st.uiCanvasGridStep, 0.005f, 0.005f, 0.10f, "%.3f");
                HelpTooltip("网格吸附步长（归一化屏幕比例，如 0.02 = 2%）");
            }

            // Clamp selection index
            if (st.selectedCustomUiIdx >= static_cast<int>(st.project.customUiWidgets.size())) {
                st.selectedCustomUiIdx = static_cast<int>(st.project.customUiWidgets.size()) - 1;
            }

            // Layout Alignment Toolbar
            {
                const bool hasSel = (st.selectedCustomUiIdx >= 0 &&
                                     st.selectedCustomUiIdx < static_cast<int>(st.project.customUiWidgets.size()));
                ImGui::BeginDisabled(!hasSel);
                auto applyAlign = [&](const char* desc, auto fn) {
                    auto before = st.project.customUiWidgets;
                    fn(st.project.customUiWidgets[static_cast<std::size_t>(st.selectedCustomUiIdx)]);
                    PushVectorEdit(st, desc, &st.project.customUiWidgets, before);
                };
                ImGui::TextDisabled("排版:");
                ImGui::SameLine();
                if (ImGui::SmallButton("左对齐")) applyAlign("UI 控件左对齐", [](CustomUiWidgetDef& w) { w.normX = 0.02f; });
                ImGui::SameLine();
                if (ImGui::SmallButton("水平居中")) applyAlign("UI 控件水平居中", [](CustomUiWidgetDef& w) { w.normX = std::clamp(0.5f - w.normW * 0.5f, 0.0f, 1.0f - w.normW); });
                ImGui::SameLine();
                if (ImGui::SmallButton("右对齐")) applyAlign("UI 控件右对齐", [](CustomUiWidgetDef& w) { w.normX = std::max(0.0f, 0.98f - w.normW); });
                ImGui::SameLine();
                if (ImGui::SmallButton("顶对齐")) applyAlign("UI 控件顶对齐", [](CustomUiWidgetDef& w) { w.normY = 0.02f; });
                ImGui::SameLine();
                if (ImGui::SmallButton("垂直居中")) applyAlign("UI 控件垂直居中", [](CustomUiWidgetDef& w) { w.normY = std::clamp(0.5f - w.normH * 0.5f, 0.0f, 1.0f - w.normH); });
                ImGui::SameLine();
                if (ImGui::SmallButton("底对齐")) applyAlign("UI 控件底对齐", [](CustomUiWidgetDef& w) { w.normY = std::max(0.0f, 0.98f - w.normH); });
                ImGui::EndDisabled();
            }

            // 16:9 Interactive WYSIWYG HUD Preview Canvas
            {
                const float availW = std::max(260.0f, ImGui::GetContentRegionAvail().x);
                const float canvasW = availW;
                const float canvasH = std::max(146.0f, canvasW * (9.0f / 16.0f));
                const ImVec2 c0 = ImGui::GetCursorScreenPos();
                const ImVec2 c1(c0.x + canvasW, c0.y + canvasH);
                ImDrawList* dl = ImGui::GetWindowDrawList();

                // Background & 16:9 viewport frame
                dl->AddRectFilledMultiColor(c0, c1,
                                            IM_COL32(16, 22, 32, 248), IM_COL32(16, 22, 32, 248),
                                            IM_COL32(10, 14, 22, 252), IM_COL32(10, 14, 22, 252));

                // Grid lines
                if (st.uiCanvasShowGrid) {
                    const float step = std::clamp(st.uiCanvasGridStep, 0.01f, 0.25f);
                    for (float gx = step; gx < 0.999f; gx += step) {
                        const float x = c0.x + gx * canvasW;
                        dl->AddLine(ImVec2(x, c0.y), ImVec2(x, c1.y), IM_COL32(120, 150, 190, 26), 1.0f);
                    }
                    for (float gy = step; gy < 0.999f; gy += step) {
                        const float y = c0.y + gy * canvasH;
                        dl->AddLine(ImVec2(c0.x, y), ImVec2(c1.x, y), IM_COL32(120, 150, 190, 26), 1.0f);
                    }
                }
                // Center axis guides (X=0.5, Y=0.5)
                const float midX = c0.x + canvasW * 0.5f;
                const float midY = c0.y + canvasH * 0.5f;
                dl->AddLine(ImVec2(midX, c0.y), ImVec2(midX, c1.y), IM_COL32(90, 195, 255, 72), 1.0f);
                dl->AddLine(ImVec2(c0.x, midY), ImVec2(c1.x, midY), IM_COL32(90, 195, 255, 72), 1.0f);
                dl->AddRect(c0, c1, IM_COL32(95, 130, 175, 190), 3.0f, 0, 1.5f);
                dl->AddText(ImVec2(c0.x + 6.0f, c0.y + 4.0f), IM_COL32(150, 175, 205, 145), "16:9 HUD 交互画布 (点击选中 / 拖拽移动 / 右下角缩放)");

                // Capture mouse interactions inside the 16:9 canvas
                ImGui::InvisibleButton("##CustomUiWysiwygCanvas", ImVec2(canvasW, canvasH),
                                       ImGuiButtonFlags_MouseButtonLeft);
                const bool canvasHovered = ImGui::IsItemHovered();
                const ImVec2 mousePos = ImGui::GetIO().MousePos;
                constexpr float kHandleHalf = 6.0f;

                auto widgetRect = [&](const CustomUiWidgetDef& w) -> std::pair<ImVec2, ImVec2> {
                    const ImVec2 off = wce::ComputeCustomUiWidgetAnchorOffset(w, ImVec2(canvasW, canvasH));
                    ImVec2 p0(c0.x + w.normX * canvasW + off.x, c0.y + w.normY * canvasH + off.y);
                    ImVec2 p1(p0.x + w.normW * canvasW, p0.y + w.normH * canvasH);
                    return {p0, p1};
                };

                // Start drag on mouse click
                if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    bool handled = false;
                    // 1) Check SE resize handle of currently selected widget first
                    if (st.selectedCustomUiIdx >= 0 &&
                        st.selectedCustomUiIdx < static_cast<int>(st.project.customUiWidgets.size())) {
                        const auto& selW = st.project.customUiWidgets[static_cast<std::size_t>(st.selectedCustomUiIdx)];
                        auto [p0, p1] = widgetRect(selW);
                        if (mousePos.x >= p1.x - kHandleHalf - 3.0f && mousePos.x <= p1.x + kHandleHalf + 3.0f &&
                            mousePos.y >= p1.y - kHandleHalf - 3.0f && mousePos.y <= p1.y + kHandleHalf + 3.0f) {
                            st.uiCanvasDragMode = 2;
                            st.uiCanvasDragStartMouse = mousePos;
                            st.uiCanvasStartX = selW.normX;
                            st.uiCanvasStartY = selW.normY;
                            st.uiCanvasStartW = selW.normW;
                            st.uiCanvasStartH = selW.normH;
                            st.uiCanvasDragBefore = st.project.customUiWidgets;
                            handled = true;
                        }
                    }
                    // 2) Otherwise hit-test widgets top-to-bottom
                    if (!handled) {
                        int hit = -1;
                        for (int wi = static_cast<int>(st.project.customUiWidgets.size()) - 1; wi >= 0; --wi) {
                            auto [p0, p1] = widgetRect(st.project.customUiWidgets[static_cast<std::size_t>(wi)]);
                            if (mousePos.x >= p0.x && mousePos.x <= p1.x && mousePos.y >= p0.y && mousePos.y <= p1.y) {
                                hit = wi;
                                break;
                            }
                        }
                        st.selectedCustomUiIdx = hit;
                        if (hit >= 0) {
                            const auto& w = st.project.customUiWidgets[static_cast<std::size_t>(hit)];
                            st.uiCanvasDragMode = 1;
                            st.uiCanvasDragStartMouse = mousePos;
                            st.uiCanvasStartX = w.normX;
                            st.uiCanvasStartY = w.normY;
                            st.uiCanvasStartW = w.normW;
                            st.uiCanvasStartH = w.normH;
                            st.uiCanvasDragBefore = st.project.customUiWidgets;
                        }
                    }
                }

                // Active drag update
                if (st.uiCanvasDragMode != 0 &&
                    st.selectedCustomUiIdx >= 0 &&
                    st.selectedCustomUiIdx < static_cast<int>(st.project.customUiWidgets.size())) {
                    auto& w = st.project.customUiWidgets[static_cast<std::size_t>(st.selectedCustomUiIdx)];
                    const float dx = (mousePos.x - st.uiCanvasDragStartMouse.x) / canvasW;
                    const float dy = (mousePos.y - st.uiCanvasDragStartMouse.y) / canvasH;
                    auto snapVal = [&](float v) {
                        if (!st.uiCanvasSnapGrid) return v;
                        const float step = std::clamp(st.uiCanvasGridStep, 0.005f, 0.25f);
                        return std::round(v / step) * step;
                    };
                    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                        if (st.uiCanvasDragMode == 1) {
                            // Drag by delta relative to grab start (anchor offset is unchanged by translation).
                            const float rawX = st.uiCanvasStartX + dx;
                            const float rawY = st.uiCanvasStartY + dy;
                            const ImVec2 off = wce::ComputeCustomUiWidgetAnchorOffset(w, ImVec2(canvasW, canvasH));
                            const ImVec2 vis0(c0.x + rawX * canvasW + off.x, c0.y + rawY * canvasH + off.y);
                            const ImVec2 vis1(vis0.x + w.normW * canvasW, vis0.y + w.normH * canvasH);
                            float ax = rawX, ay = rawY;
                            if (vis0.x < c0.x) ax -= (vis0.x - c0.x) / canvasW;
                            else if (vis1.x > c1.x) ax -= (vis1.x - c1.x) / canvasW;
                            if (vis0.y < c0.y) ay -= (vis0.y - c0.y) / canvasH;
                            else if (vis1.y > c1.y) ay -= (vis1.y - c1.y) / canvasH;
                            w.normX = std::clamp(snapVal(ax), -0.2f, 1.2f);
                            w.normY = std::clamp(snapVal(ay), -0.2f, 1.2f);
                            st.projectDirty = true;
                        } else if (st.uiCanvasDragMode == 2) {
                            w.normW = std::clamp(snapVal(st.uiCanvasStartW + dx), 0.03f, std::max(0.03f, 1.0f - w.normX));
                            w.normH = std::clamp(snapVal(st.uiCanvasStartH + dy), 0.025f, std::max(0.025f, 1.0f - w.normY));
                            st.projectDirty = true;
                        }
                    } else {
                        const bool changed = (std::abs(w.normX - st.uiCanvasStartX) > 1e-4f ||
                                              std::abs(w.normY - st.uiCanvasStartY) > 1e-4f ||
                                              std::abs(w.normW - st.uiCanvasStartW) > 1e-4f ||
                                              std::abs(w.normH - st.uiCanvasStartH) > 1e-4f);
                        if (changed) {
                            PushVectorEdit(st,
                                           st.uiCanvasDragMode == 1 ? ("移动 UI 控件 " + w.id) : ("缩放 UI 控件 " + w.id),
                                           &st.project.customUiWidgets, st.uiCanvasDragBefore);
                        }
                        st.uiCanvasDragMode = 0;
                    }
                } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    st.uiCanvasDragMode = 0;
                }

                // Render widgets onto the 16:9 canvas
                dl->PushClipRect(c0, c1, true);
                wce::DrawCustomUiWidgets(dl, c0, ImVec2(canvasW, canvasH), st.project.customUiWidgets,
                    [&st](const std::string& p) -> uint64_t {
                        return st.renderer.getHdUiTexture(p);
                    });
                for (int wi = 0; wi < static_cast<int>(st.project.customUiWidgets.size()); ++wi) {
                    const auto& w = st.project.customUiWidgets[static_cast<std::size_t>(wi)];
                    auto [p0, p1] = widgetRect(w);
                    const bool isSel = (wi == st.selectedCustomUiIdx);

                    if (isSel) {
                        dl->AddRect(p0, p1, IM_COL32(255, 222, 72, 255), 3.0f, 0, 2.2f);
                        // Highlight center alignment guides if close to center
                        const float cx = w.normX + w.normW * 0.5f;
                        const float cy = w.normY + w.normH * 0.5f;
                        if (std::abs(cx - 0.5f) < 0.01f) {
                            dl->AddLine(ImVec2(midX, c0.y), ImVec2(midX, c1.y), IM_COL32(255, 222, 72, 220), 1.6f);
                        }
                        if (std::abs(cy - 0.5f) < 0.01f) {
                            dl->AddLine(ImVec2(c0.x, midY), ImVec2(c1.x, midY), IM_COL32(255, 222, 72, 220), 1.6f);
                        }
                        // SE resize handle
                        const ImVec2 h0(p1.x - kHandleHalf, p1.y - kHandleHalf);
                        const ImVec2 h1(p1.x + kHandleHalf, p1.y + kHandleHalf);
                        dl->AddRectFilled(h0, h1, IM_COL32(255, 222, 72, 255), 2.0f);
                        dl->AddRect(h0, h1, IM_COL32(25, 20, 10, 255), 2.0f, 0, 1.2f);
                        // Live geometry readout badge
                        const std::string geo = std::format("({:.2f}, {:.2f}) {:.2f}x{:.2f}", w.normX, w.normY, w.normW, w.normH);
                        dl->AddText(ImVec2(p0.x, std::max(c0.y + 18.0f, p0.y - 16.0f)), IM_COL32(255, 236, 130, 245), geo.c_str());
                    }
                }
                dl->PopClipRect();
            }

            ImGui::Separator();
            static int uiEditing = -1;
            static std::vector<CustomUiWidgetDef> uiEditBefore;
            for (int wi = 0; wi < static_cast<int>(st.project.customUiWidgets.size()); ++wi) {
                auto& w = st.project.customUiWidgets[static_cast<std::size_t>(wi)];
                auto uisBefore = st.project.customUiWidgets;
                bool uiDeact = false;
                auto trackUi = [&]() {
                    if (ImGui::IsItemActivated() && uiEditing != wi) { uiEditing = wi; uiEditBefore = uisBefore; }
                    if (ImGui::IsItemDeactivatedAfterEdit()) uiDeact = true;
                };
                ImGui::PushID(wi);
                const bool isSel = (wi == st.selectedCustomUiIdx);
                ImGuiTreeNodeFlags nodeFlags = isSel ? (ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Selected) : 0;
                if (ImGui::TreeNodeEx(std::format("{} [{}]", w.id, w.kind).c_str(), nodeFlags)) {
                    if (ImGui::IsItemClicked()) st.selectedCustomUiIdx = wi;
                    ImGui::Checkbox("可见##vis", &w.visible);
                    ImGui::SameLine();
                    static const char* kKinds[] = {"panel", "text", "bar", "button", "icon"};
                    int kindIdx = 0;
                    for (int i = 0; i < 5; ++i) if (w.kind == kKinds[i]) kindIdx = i;
                    ImGui::SetNextItemWidth(110);
                    if (ImGui::Combo("类型", &kindIdx, kKinds, 5)) { w.kind = kKinds[kindIdx]; st.projectDirty = true; }
                    if (ImGui::IsItemDeactivatedAfterEdit()) PushVectorEdit(st, "修改 UI 控件类型", &st.project.customUiWidgets, uisBefore);
                    ImGui::SetNextItemWidth(200);
                    if (EditorInputStdString("控件 ID", w.id)) { st.projectDirty = true; } trackUi();
                    if (EditorInputStdString("显示文本", w.text)) { st.projectDirty = true; } trackUi();
                    {
                        struct AnchorOpt { const char* key; const char* label; };
                        static const AnchorOpt kAnchors[] = {
                            {"top_left", "屏幕左上 (top_left)"}, {"top_center", "屏幕上中 (top_center)"},
                            {"top_right", "屏幕右上 (top_right)"}, {"center", "正中央 (center)"},
                            {"bottom_left", "屏幕左下 (bottom_left)"}, {"bottom_center", "屏幕下中 (bottom_center)"},
                            {"bottom_right", "屏幕右下 (bottom_right)"},
                        };
                        int aIdx = 0;
                        for (int i = 0; i < 7; ++i) if (w.anchor == kAnchors[i].key) aIdx = i;
                        ImGui::SetNextItemWidth(210);
                        if (ImGui::BeginCombo("锚点位置##uianchor", kAnchors[aIdx].label)) {
                            for (int i = 0; i < 7; ++i) {
                                if (ImGui::Selectable(kAnchors[i].label, aIdx == i)) {
                                    w.anchor = kAnchors[i].key;
                                    PushVectorEdit(st, "修改 UI 控件锚点", &st.project.customUiWidgets, uisBefore);
                                }
                            }
                            ImGui::EndCombo();
                        }
                        HelpTooltip("锚点决定控件哪个角/边对齐到位置 (X,Y)；选 center 时位置即屏幕中心锚点");
                    }
                    if (ImGui::SliderFloat2("位置 (X,Y)", &w.normX, -0.2f, 1.2f)) st.projectDirty = true; trackUi();
                    if (ImGui::SliderFloat2("尺寸 (W,H)", &w.normW, 0.03f, 1.0f)) st.projectDirty = true; trackUi();
                    if (ImGui::ColorEdit4("面板背景色", &w.color.r)) st.projectDirty = true; trackUi();
                    if (w.kind == "bar") {
                        if (ImGui::SliderFloat("进度值", &w.barValue, 0.0f, 1.0f)) st.projectDirty = true; trackUi();
                        if (ImGui::ColorEdit4("进度条填充色", &w.barColor.r)) st.projectDirty = true; trackUi();
                        static const char* kBindKeys[] = {"none", "hero_hp", "hero_mana", "wave_progress", "boss_hp"};
                        static const char* kBindLabels[] = {"none (手动/触发器设值)", "hero_hp (英雄生命)", "hero_mana (英雄法力)", "wave_progress (波次进度)", "boss_hp (首领生命)"};
                        int bIdx = 0;
                        for (int i = 0; i < 5; ++i) if (w.bindTarget == kBindKeys[i]) bIdx = i;
                        ImGui::SetNextItemWidth(230);
                        if (ImGui::Combo("自动绑定数据源##uibarbind", &bIdx, kBindLabels, 5)) {
                            w.bindTarget = kBindKeys[bIdx];
                            PushVectorEdit(st, "修改进度条自动绑定", &st.project.customUiWidgets, uisBefore);
                        }
                        HelpTooltip("绑定后运行时自动按英雄生命/法力、波次或首领血量刷新进度条，覆盖手动进度值");
                    }
                    if (w.kind == "icon") {
                        ImGui::SetNextItemWidth(280);
                        if (EditorInputStdString("图标贴图路径##uiiconpath", w.iconPath)) { st.projectDirty = true; } trackUi();
                        HelpTooltip("例如 imported/icon.png 或内置 ui/... 贴图虚拟路径");
                        if (ImGui::BeginCombo("从已导入贴图选择##uiiconpick", w.iconPath.empty() ? "(选择已导入贴图)" : w.iconPath.c_str())) {
                            for (const auto& ia : st.project.importedAssets) {
                                if (ia.kind != "texture") continue;
                                if (ImGui::Selectable(ia.virtualPath.c_str(), w.iconPath == ia.virtualPath)) {
                                    w.iconPath = ia.virtualPath;
                                    PushVectorEdit(st, "选择 UI 图标贴图", &st.project.customUiWidgets, uisBefore);
                                }
                            }
                            ImGui::EndCombo();
                        }
                    }
                    if (w.kind != "icon") {
                        if (ImGui::SliderFloat("字号", &w.fontSize, 0.0f, 48.0f, w.fontSize <= 0.01f ? "默认(16px)" : "%.0fpx")) st.projectDirty = true; trackUi();
                    }
                    if (w.kind == "button") {
                        ImGui::SetNextItemWidth(260);
                        if (EditorInputStdString("按钮事件标签 eventTag##uievtag", w.eventTag)) { st.projectDirty = true; } trackUi();
                        HelpTooltip("可选：按钮事件标签（可用积木「按钮点击事件标签」读取；留空则用按钮 ID）");
                        if (EditorInputStdStringMultiline("点击回调 Lua 代码", w.luaCallback, ImVec2(-1, 48))) { st.projectDirty = true; } trackUi();
                        HelpTooltip("若填写 Lua 语句（含括号/赋值等），点击时立即执行该代码；若只填一个纯标识符（如 my_tag），视为事件标签，不会执行代码，可在触发器中通过「按钮点击事件标签」读取。无论哪种情况都会触发 OnUiButtonClick，事件文本为控件 ID（可用「事件文本」积木读取）。");
                    }
                    if (ImGui::SmallButton("删除控件")) {
                        st.project.customUiWidgets.erase(st.project.customUiWidgets.begin() + wi);
                        if (st.selectedCustomUiIdx == wi) st.selectedCustomUiIdx = -1;
                        else if (st.selectedCustomUiIdx > wi) --st.selectedCustomUiIdx;
                        PushVectorEdit(st, "删除 UI 控件", &st.project.customUiWidgets, uisBefore);
                        ImGui::TreePop(); ImGui::PopID(); break;
                    }
                    if (uiDeact) {
                        PushVectorEdit(st, "修改 UI 控件 " + w.id, &st.project.customUiWidgets, uiEditBefore);
                        uiEditing = -1;
                    }
                    ImGui::TreePop();
                } else if (ImGui::IsItemClicked()) {
                    st.selectedCustomUiIdx = wi;
                }
                ImGui::Separator();
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }

        // 4. Asset Import Manager (Ref Counting / Replace / Delete / Drag-and-Drop to Viewport & ObjectDB!)
        if (ImGui::BeginTabItem("导入与资产管理器", nullptr, storyTabFlags(3))) {
            if (ImGui::Button("刷新 assets/ 目录")) {
                st.assets.scanAssetDirectory(std::filesystem::path(WCE_SOURCE_DIR) / "assets");
            }
            ImGui::SameLine();
            if (ImGui::Button("导入外部资源文件 (glb/png/wav)...")) {
                if (auto picked = OpenExternalAssetDialog(); picked) {
                    st.statusBanner = ImportExternalAsset(st, *picked);
                    st.reloadImportedTerrainTextures();
                    st.projectDirty = true;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("生成并导入示例 glTF 模型")) {
                auto samplePath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "models" / "arcane_obelisk.gltf";
                std::string err;
                ImportedMesh mesh;
                if (AssetLibrary::ExportSampleGltfAsset(samplePath, &err) &&
                    st.assets.importGltfMesh(samplePath, mesh, &err)) {
                    st.renderer.uploadCustomMesh(mesh.id, mesh);
                    st.placeDoodadProto.clear();
                    st.placeDoodadKind = mesh.id;
                    st.assets.scanAssetDirectory(std::filesystem::path(WCE_SOURCE_DIR) / "assets");
                    st.statusBanner = std::format("已导入 glTF 2.0 网格 {} ({} 顶点, 骨骼={})",
                                                  mesh.id, mesh.vertices.size(), mesh.boneNames.size());
                } else {
                    st.statusBanner = "glTF 导入失败: " + err;
                }
            }
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##AssetSearch", "搜索资产名称或路径...", st.assetSearchBuf, sizeof(st.assetSearchBuf));
            ImGui::Separator();

            ImGui::Text("高清包骨骼模型: %zu | 自定义 glTF: %zu | 目录资产: %zu",
                        st.renderer.hdArtPack().models().size(), st.assets.meshes().size(), st.assets.catalog().size());
            ImGui::TextDisabled("提示：可直接拖拽下方模型到 3D 视口摆放，或拖到物编 model_kind 字段！");

            if (ImGui::CollapsingHeader("已导入外部资源（随地图打包进 .wmap）", ImGuiTreeNodeFlags_DefaultOpen)) {
                if (st.project.importedAssets.empty()) ImGui::TextDisabled("暂无外部导入资源");
                int delImpIdx = -1;
                auto assetsBefore = st.project.importedAssets;
                for (int ii = 0; ii < static_cast<int>(st.project.importedAssets.size()); ++ii) {
                    auto& ia = st.project.importedAssets[static_cast<std::size_t>(ii)];
                    ImGui::PushID(9000 + ii);
                    const bool missing = !std::filesystem::exists(ia.hostPath);
                    ImGui::Text("[%s] %s", ia.kind.c_str(), ia.virtualPath.c_str());
                    ImGui::SameLine();
                    if (ImGui::SmallButton("导出")) {
                        auto dest = SaveExternalAssetDialog(std::filesystem::path(ia.hostPath).filename().string());
                        if (dest) {
                            std::error_code ec;
                            std::filesystem::copy_file(ia.hostPath, *dest,
                                                       std::filesystem::copy_options::overwrite_existing, ec);
                            st.statusBanner = ec ? ("导出失败: " + ec.message()) : ("已导出到 " + dest->string());
                        }
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("重新导入")) {
                        st.statusBanner = ImportExternalAsset(st, ia.hostPath, false);
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("移除")) delImpIdx = ii;
                    if (missing) {
                        ImGui::SameLine();
                        ImGui::TextColored({1.0f, 0.35f, 0.35f, 1.0f}, "源文件缺失");
                    }
                    ImGui::TextColored({0.62f, 0.64f, 0.68f, 1.0f}, "源: %s", ia.hostPath.c_str());
                    std::string newPath = ia.virtualPath;
                    ImGui::SetNextItemWidth(360);
                    if (EditorInputStdString("打包路径##vpath", newPath, ImGuiInputTextFlags_EnterReturnsTrue)) {
                        bool duplicate = newPath.empty();
                        for (int oi = 0; oi < static_cast<int>(assetsBefore.size()); ++oi) {
                            if (oi != ii && assetsBefore[static_cast<std::size_t>(oi)].virtualPath == newPath) duplicate = true;
                        }
                        if (duplicate) {
                            st.statusBanner = "打包路径为空或与已有资源重复，未修改";
                        } else {
                            ia.virtualPath = newPath;
                            PushVectorEdit(st, "修改导入资源打包路径", &st.project.importedAssets, assetsBefore);
                            st.reloadImportedTerrainTextures();
                        }
                    }
                    ImGui::PopID();
                }
                if (delImpIdx >= 0) {
                    st.project.importedAssets.erase(st.project.importedAssets.begin() + delImpIdx);
                    PushVectorEdit(st, "移除导入资源", &st.project.importedAssets, assetsBefore);
                }
            }

            if (ImGui::CollapsingHeader("已导入自定义 glTF 网格", ImGuiTreeNodeFlags_DefaultOpen)) {
                for (const auto& [mid, mesh] : st.assets.meshes()) {
                    if (!ContainsCaseInsensitive(mid, st.assetSearchBuf)) continue;
                    int refCnt = CountMeshAssetReferences(st, mid);
                    ImGui::PushID(mid.c_str());
                    ImGui::Selectable(std::format("[glTF] {} ({}顶, 引用:{})", mid, mesh.vertices.size(), refCnt).c_str());
                    if (ImGui::BeginDragDropSource()) {
                        ImGui::SetDragDropPayload("WCE_ASSET_DOODAD", mid.c_str(), mid.size() + 1);
                        ImGui::Text("拖放模型: %s", mid.c_str());
                        ImGui::EndDragDropSource();
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("设为装饰刷")) { st.placeDoodadProto.clear(); st.placeDoodadKind = mid; st.activeTool = ViewportTool::PlaceDoodad; }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("替换为石柱")) {
                        auto before = st.project.terrain.doodads();
                        auto after = before;
                        for (auto& d : after) if (d.kind == mid) d.kind = "pillar";
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "替换装饰物模型 " + mid + " -> pillar",
                            [&st, after]() { st.project.terrain.doodads() = after; st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.doodads() = before; st.projectDirty = true; }
                        ));
                    }
                    ImGui::PopID();
                }
            }

            if (ImGui::CollapsingHeader("高清美术包内置模型 (wce_hd_art.wmap)")) {
                static int hdCatIdx = 0;
                static const char* kHdCatKeys[] = {"", "bosses", "classes", "units", "structures", "doodads", "destructibles", "summons", "weapons"};
                static const char* kHdCatLabels[] = {"全部", "Boss", "职业", "单位", "建筑", "装饰物", "可破坏物", "召唤物", "武器"};
                ImGui::SetNextItemWidth(160);
                ImGui::Combo("模型分类##hdcat", &hdCatIdx, kHdCatLabels, 9);
                const std::string activeCat = kHdCatKeys[std::clamp(hdCatIdx, 0, 8)];
                for (const auto& [mk, mdl] : st.renderer.hdArtPack().models()) {
                    const std::string cat = st.renderer.hdArtPack().modelCategory(mk);
                    if (!activeCat.empty() && cat != activeCat) continue;
                    if (!ContainsCaseInsensitive(mk, st.assetSearchBuf) && !ContainsCaseInsensitive(cat, st.assetSearchBuf)) continue;
                    int refCnt = CountMeshAssetReferences(st, mk);
                    ImGui::PushID(mk.c_str());
                    ImGui::Selectable(std::format("[{}] {} ({}顶, 引用:{})", cat, mk, mdl.vertices.size(), refCnt).c_str());
                    if (ImGui::BeginDragDropSource()) {
                        ImGui::SetDragDropPayload("WCE_ASSET_DOODAD", mk.c_str(), mk.size() + 1);
                        ImGui::Text("拖放高清模型: %s (%s)", mk.c_str(), cat.c_str());
                        ImGui::EndDragDropSource();
                    }
                    ImGui::PopID();
                }
            }

            ImGui::Separator();
            ImGui::TextDisabled("音效试听:");
            for (const auto& cid : st.audio.listClipIds()) {
                if (ImGui::SmallButton(("▶ " + cid).c_str())) st.audio.playSfx(cid, 0.85f);
                ImGui::SameLine();
            }
            ImGui::NewLine();
            ImGui::Separator();
            ImGui::BeginChild("AssetCatalogList", ImVec2(0, 0), true);
            for (const auto& entry : st.assets.catalog()) {
                if (!ContainsCaseInsensitive(entry.relativePath, st.assetSearchBuf) && !ContainsCaseInsensitive(entry.kind, st.assetSearchBuf)) continue;
                ImGui::TextDisabled("[%s] %s (%llu B)", entry.kind.c_str(), entry.relativePath.c_str(),
                                    static_cast<unsigned long long>(entry.sizeBytes));
            }
            ImGui::EndChild();

            // Custom minimap reference backdrop (persisted into map.json / .wmap).
            ImGui::Separator();
            const auto mapBefore = st.project.minimapImage;
            if (ImGui::BeginCombo("自定义小地图参考底图##minimapImage", st.project.minimapImage.empty() ? "(自动地形小地图)" : st.project.minimapImage.c_str())) {
                if (ImGui::Selectable("(自动地形小地图)", st.project.minimapImage.empty())) st.project.minimapImage.clear();
                for (const auto& ia : st.project.importedAssets) {
                    if (ia.kind != "texture") continue;
                    if (ImGui::Selectable(ia.virtualPath.c_str(), st.project.minimapImage == ia.virtualPath)) st.project.minimapImage = ia.virtualPath;
                }
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("自定义小地图参考底图：实时渲染进编辑器与 GameClient 的小地图/世界地图底图（单位、迷雾与镜头框仍实时叠加）。需先导入贴图。");
            if (st.project.minimapImage != mapBefore) {
                const std::string beforeVal = mapBefore, afterVal = st.project.minimapImage;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "修改自定义小地图参考底图",
                    [&st, afterVal]() { st.project.minimapImage = afterVal; st.projectDirty = true; },
                    [&st, beforeVal]() { st.project.minimapImage = beforeVal; st.projectDirty = true; }));
                st.projectDirty = true;
            }
            ImGui::EndTabItem();
        }

        // 5. RPG World Systems
        if (ImGui::BeginTabItem("战役编辑器", nullptr, storyTabFlags(4))) {
            const std::filesystem::path campaignFile =
                st.projectDir.empty() ? std::filesystem::path("campaign.json") : st.projectDir / "campaign.json";
            static std::filesystem::path s_loadedCampaignForDir;
            if (!st.campaignLoaded || s_loadedCampaignForDir != st.projectDir) {
                st.campaignLoaded = true;
                s_loadedCampaignForDir = st.projectDir;
                std::error_code ec;
                if (std::filesystem::exists(campaignFile, ec)) {
                    std::string err;
                    if (!LoadCampaignJson(st.campaign, campaignFile, &err)) st.statusBanner = "载入战役失败: " + err;
                    st.campaignLoaded = true;
                }
                st.project.campaign = st.campaign;
                st.project.hasCampaign = true;
            }
            ImGui::TextDisabled("战役文件: %s", campaignFile.string().c_str());
            auto commitCampaignEdit = [&](const char* label, const CampaignDef& before, const CampaignDef& after) {
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    label,
                    [&st, after]() { st.campaign = after; st.project.campaign = after; st.project.hasCampaign = true; st.projectDirty = true; },
                    [&st, before]() { st.campaign = before; st.project.campaign = before; st.project.hasCampaign = true; st.projectDirty = true; }));
                st.projectDirty = true;
                st.project.campaign = after;
                st.project.hasCampaign = true;
            };
            static ImGuiID s_campEditItem = 0;
            static CampaignDef s_campActiveBefore;
            auto trackCampField = [&](const CampaignDef& frameBefore, const char* lbl) {
                TrackImGuiWidgetEdit(s_campEditItem, s_campActiveBefore, frameBefore, st.campaign,
                    [&](const CampaignDef& b, const CampaignDef& a) { commitCampaignEdit(lbl, b, a); });
            };
            CampaignDef campFrame = st.campaign;
            EditorInputStdString("战役 ID", st.campaign.id);
            trackCampField(campFrame, "修改战役 ID");
            campFrame = st.campaign;
            EditorInputStdString("名称", st.campaign.name);
            trackCampField(campFrame, "修改战役名称");
            campFrame = st.campaign;
            EditorInputStdStringMultiline("简介", st.campaign.description, ImVec2(-1, 48));
            trackCampField(campFrame, "修改战役简介");
            campFrame = st.campaign;
            EditorInputStdString("战役按钮文字 buttonLabel", st.campaign.buttonLabel);
            trackCampField(campFrame, "修改战役按钮文字");
            HelpTooltip("战役选择界面按钮显示文字，默认“进入战役”");
            campFrame = st.campaign;
            if (ImGui::BeginCombo("战役载入图 loadingImage", st.campaign.loadingImage.empty() ? "(无载入图)" : st.campaign.loadingImage.c_str())) {
                if (ImGui::Selectable("(无载入图)", st.campaign.loadingImage.empty())) st.campaign.loadingImage.clear();
                for (const auto& ia : st.project.importedAssets) {
                    if (ia.kind != "texture") continue;
                    if (ImGui::Selectable(ia.virtualPath.c_str(), st.campaign.loadingImage == ia.virtualPath)) st.campaign.loadingImage = ia.virtualPath;
                }
                ImGui::EndCombo();
            }
            trackCampField(campFrame, "修改战役载入图");
            campFrame = st.campaign;
            ImGui::Checkbox("随 .wmap 打包战役配置 (packIntoWmap)", &st.campaign.packIntoWmap);
            trackCampField(campFrame, "切换随 wmap 打包战役配置");
            if (ImGui::Checkbox("允许跳关 (Allow map jump)", &st.campaign.allowMapJump)) {
                const CampaignDef after = st.campaign;
                CampaignDef before = after;
                before.allowMapJump = !after.allowMapJump;
                commitCampaignEdit("切换战役允许跳关", before, after);
            }
            ImGui::SameLine();
            if (ImGui::Checkbox("继承英雄等级", &st.campaign.carryHeroLevel)) {
                const CampaignDef after = st.campaign;
                CampaignDef before = after;
                before.carryHeroLevel = !after.carryHeroLevel;
                commitCampaignEdit("切换战役继承英雄等级", before, after);
            }
            ImGui::SetNextItemWidth(160);
            campFrame = st.campaign;
            ImGui::SliderInt("起始地图序号", &st.campaign.startMapIndex, 0,
                             std::max(0, static_cast<int>(st.campaign.maps.size()) - 1));
            trackCampField(campFrame, "修改战役起始地图");

            if (ImGui::Button("保存战役")) {
                std::string err;
                st.project.campaign = st.campaign;
                st.project.hasCampaign = true;
                st.campaignLoaded = true;
                if (SaveCampaignJson(st.campaign, campaignFile, &err)) st.statusBanner = "战役已保存: " + campaignFile.string();
                else st.statusBanner = "保存战役失败: " + err;
            }
            ImGui::SameLine();
            if (ImGui::Button("重新载入")) {
                std::string err;
                if (LoadCampaignJson(st.campaign, campaignFile, &err)) {
                    st.project.campaign = st.campaign;
                    st.project.hasCampaign = true;
                    st.statusBanner = "战役已重新载入";
                } else st.statusBanner = "载入战役失败: " + err;
            }
            ImGui::SameLine();
            if (ImGui::Button("+ 从同级目录添加 .wmap")) {
                std::error_code ec;
                std::filesystem::path dir = st.projectDir.parent_path();
                if (dir.empty()) dir = st.projectDir;
                int added = 0;
                for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
                    if (it->path().extension() != ".wmap") continue;
                    const std::string rel = it->path().filename().string();
                    const bool dup = std::any_of(st.campaign.maps.begin(), st.campaign.maps.end(),
                                                 [&](const CampaignMapEntry& m) { return m.path == rel; });
                    if (dup) continue;
                    CampaignMapEntry e;
                    e.path = rel;
                    e.name = it->path().stem().string();
                    st.campaign.maps.push_back(std::move(e));
                    ++added;
                }
                st.statusBanner = std::format("已添加 {} 张地图到战役", added);
            }

            ImGui::Separator();
            ImGui::Text("地图序列 (%d)", static_cast<int>(st.campaign.maps.size()));
            for (int mi = 0; mi < static_cast<int>(st.campaign.maps.size()); ++mi) {
                auto& m = st.campaign.maps[static_cast<std::size_t>(mi)];
                ImGui::PushID(77000 + mi);
                ImGui::Text("%d.", mi + 1);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(220);
                campFrame = st.campaign;
                EditorInputStdString("##mname", m.name);
                trackCampField(campFrame, "修改战役地图名称");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(240);
                campFrame = st.campaign;
                EditorInputStdString("##mpath", m.path);
                trackCampField(campFrame, "修改战役章节路径");
                HelpTooltip("章节 .wmap 路径（相对 campaign.json 或绝对路径），也可从右侧下拉选择附近 .wmap");
                ImGui::SameLine();
                if (ImGui::BeginCombo("##mpathpick", "选 .wmap")) {
                    std::vector<std::filesystem::path> searchDirs;
                    if (!st.projectDir.empty()) {
                        searchDirs.push_back(st.projectDir);
                        if (!st.projectDir.parent_path().empty()) searchDirs.push_back(st.projectDir.parent_path());
                    }
                    for (const auto& dir : searchDirs) {
                        std::error_code ec;
                        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
                            if (!it->is_regular_file(ec) || it->path().extension() != ".wmap") continue;
                            const std::string fn = it->path().filename().string();
                            if (ImGui::Selectable((fn + "##" + it->path().string()).c_str())) {
                                st.campaign.maps[static_cast<std::size_t>(mi)].path = fn;
                                commitCampaignEdit("选择战役章节 .wmap", campFrame, st.campaign);
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(260);
                campFrame = st.campaign;
                EditorInputStdString("##mvars", m.carryVariables);
                trackCampField(campFrame, "修改战役跨图变量");
                ImGui::SameLine();
                if (ImGui::Checkbox("英雄", &m.carryHeroes)) {
                    st.project.campaign = st.campaign;
                    st.project.hasCampaign = true;
                    st.projectDirty = true;
                }
                ImGui::SameLine();
                if (ImGui::Checkbox("物品", &m.carryItems)) {
                    st.project.campaign = st.campaign;
                    st.project.hasCampaign = true;
                    st.projectDirty = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("↑") && mi > 0) {
                    const CampaignDef before = st.campaign;
                    std::swap(st.campaign.maps[static_cast<std::size_t>(mi)],
                              st.campaign.maps[static_cast<std::size_t>(mi - 1)]);
                    commitCampaignEdit("上移战役地图", before, st.campaign);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("↓") && mi + 1 < static_cast<int>(st.campaign.maps.size())) {
                    const CampaignDef before = st.campaign;
                    std::swap(st.campaign.maps[static_cast<std::size_t>(mi)],
                              st.campaign.maps[static_cast<std::size_t>(mi + 1)]);
                    commitCampaignEdit("下移战役地图", before, st.campaign);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("删除")) {
                    const CampaignDef before = st.campaign;
                    st.campaign.maps.erase(st.campaign.maps.begin() + mi);
                    commitCampaignEdit("删除战役地图", before, st.campaign);
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
            ImGui::TextDisabled("运行时按本序列推进；英雄/物品/变量按每张图的勾选跨图继承。");

            // --- Campaign packaging & GameClient playtest ---
            // Returns dist directory on success (all local chapters packed as relative .wmap + campaign.json).
            auto packAllLocalChapters = [&]() -> std::filesystem::path {
                if (st.projectDir.empty()) {
                    st.statusBanner = "请先保存当前工程（Ctrl+S），再打包战役目录";
                    return {};
                }
                if (st.campaign.maps.empty()) {
                    st.statusBanner = "战役章节列表为空：请先点击“+ 从同级目录添加 .wmap”或将当前工程加入章节";
                    return {};
                }
                const auto distDir = std::filesystem::absolute(st.projectDir / "dist_campaign").lexically_normal();
                std::error_code ec;
                std::filesystem::create_directories(distDir, ec);
                if (ec) { st.statusBanner = "创建战役输出目录失败: " + ec.message(); return {}; }

                CampaignDef outCamp = st.campaign;
                for (std::size_t i = 0; i < outCamp.maps.size(); ++i) {
                    auto& em = outCamp.maps[i];
                    std::filesystem::path srcPath(em.path);
                    std::filesystem::path absSrc = srcPath;
                    if (absSrc.is_relative()) {
                        const auto candProject = st.projectDir / srcPath;
                        const auto candParent = st.projectDir.parent_path() / srcPath;
                        const auto candDist = distDir / srcPath;
                        if (std::filesystem::exists(candProject, ec)) absSrc = candProject;
                        else if (std::filesystem::exists(candParent, ec)) absSrc = candParent;
                        else absSrc = candDist;
                    }
                    const std::string cleanName = srcPath.stem().empty() ? (em.name.empty() ? ("chapter_" + std::to_string(i + 1)) : em.name) : srcPath.stem().string();
                    std::string outFileName = cleanName + ".wmap";
                    const auto outWmap = distDir / outFileName;

                    const bool isCurrentProject =
                        (srcPath.empty() || srcPath == ".") ||
                        (std::filesystem::absolute(absSrc).lexically_normal() == std::filesystem::absolute(st.projectDir).lexically_normal());
                    if (isCurrentProject) {
                        MapProject projToPack = st.project;
                        projToPack.campaign = st.campaign;
                        projToPack.hasCampaign = true;
                        auto rep = MapPacker::PackToWmap(projToPack, outWmap);
                        if (!rep.ok) {
                            st.statusBanner = "打包章节失败 (" + outFileName + "): " + (rep.errors.empty() ? std::string("未知错误") : rep.errors.front());
                            return {};
                        }
                    } else if (std::filesystem::is_directory(absSrc, ec) && std::filesystem::exists(absSrc / "map.json", ec)) {
                        MapProject proj;
                        std::string err;
                        if (!proj.loadFromDirectory(absSrc, st.schemaDir, &err)) {
                            st.statusBanner = "读取章节工程目录失败 (" + absSrc.string() + "): " + err;
                            return {};
                        }
                        proj.campaign = st.campaign;
                        proj.hasCampaign = true;
                        auto rep = MapPacker::PackToWmap(proj, outWmap);
                        if (!rep.ok) {
                            st.statusBanner = "打包章节失败 (" + outFileName + "): " + (rep.errors.empty() ? std::string("未知错误") : rep.errors.front());
                            return {};
                        }
                    } else if (std::filesystem::exists(absSrc, ec)) {
                        if (std::filesystem::absolute(absSrc).lexically_normal() == outWmap.lexically_normal()) {
                            em.path = outFileName;
                            continue;
                        }
                        std::error_code copyEc;
                        std::filesystem::copy_file(absSrc, outWmap, std::filesystem::copy_options::overwrite_existing, copyEc);
                        if (copyEc) { st.statusBanner = "复制章节 .wmap 失败: " + copyEc.message(); return {}; }
                    } else {
                        st.statusBanner = "找不到章节来源文件/目录: " + em.path + "（可填当前工程目录或现有 .wmap 路径）";
                        return {};
                    }
                    em.path = outFileName;
                }
                std::string err;
                if (!SaveCampaignJson(outCamp, distDir / "campaign.json", &err)) {
                    st.statusBanner = "写入 campaign.json 失败: " + err;
                    return {};
                }
                st.campaign.maps = outCamp.maps;
                st.project.campaign = st.campaign;
                st.project.hasCampaign = true;
                st.projectDirty = true;
                return distDir;
            };

            if (ImGui::Button("打包当前地图战役配置 .wmap")) {
                if (st.projectDir.empty()) {
                    st.statusBanner = "请先保存当前工程（Ctrl+S），再导出战役 .wmap";
                } else {
                    MapProject proj = st.project;
                    proj.campaign = st.campaign;
                    proj.hasCampaign = true;
                    const std::string fileStem = st.campaign.id.empty() ? st.projectDir.filename().string() : st.campaign.id;
                    const auto outPath = st.projectDir / (fileStem + ".wmap");
                    auto rep = MapPacker::PackToWmap(proj, outPath);
                    if (rep.ok) st.statusBanner = "已导出带战役配置的地图包: " + outPath.string() + "（各章节可在工程目录分别用文件菜单导出）";
                    else st.statusBanner = "导出失败: " + (rep.errors.empty() ? std::string("未知错误") : rep.errors.front());
                }
            }
            HelpTooltip("把当前内存工程（已嵌入 campaign 配置）打包为 <projectDir>/<战役ID>.wmap。");
            ImGui::SameLine();
            if (ImGui::Button("一键打包全部本地章节并生成 campaign.json")) {
                const auto dir = packAllLocalChapters();
                if (!dir.empty()) {
                    st.statusBanner = std::format("战役包已生成: {}（含 {} 个 .wmap 与 campaign.json，可直接分发）", dir.string(), st.campaign.maps.size());
                    Logger::Instance().info("编辑器", "{}", st.statusBanner);
                }
            }
            ImGui::TextDisabled("一键打包输出目录结构：dist_campaign/  ->  campaign.json + 每章 <名称>.wmap（campaign.json 内 path 自动改为相对文件名）。");
            if (ImGui::Button("在 GameClient 中测试战役（从当前选中章节）")) {
                const auto dir = packAllLocalChapters();
                if (!dir.empty()) {
#ifdef _WIN32
                    wchar_t selfBuf[MAX_PATH] = {};
                    std::filesystem::path exe;
                    if (GetModuleFileNameW(nullptr, selfBuf, MAX_PATH) != 0) {
                        const auto selfDir = std::filesystem::path(selfBuf).parent_path();
                        const std::filesystem::path cands[] = {
                            selfDir / L"GameClient.exe",
                            selfDir.parent_path().parent_path() / L"GameClient" / L"Release" / L"GameClient.exe",
                            selfDir.parent_path().parent_path() / L"GameClient" / L"Debug" / L"GameClient.exe",
                            selfDir.parent_path().parent_path().parent_path() / L"Release" / L"GameClient.exe",
                        };
                        for (const auto& c : cands) if (std::filesystem::is_regular_file(c)) { exe = c; break; }
                    }
                    if (exe.empty()) {
                        st.statusBanner = "未找到 GameClient.exe，请先构建 GameClient";
                    } else {
                        int chapterIdx = std::clamp(st.campaign.startMapIndex, 0, std::max(0, static_cast<int>(st.campaign.maps.size()) - 1));
                        const auto jsonAbs = std::filesystem::absolute(dir / "campaign.json").lexically_normal();
                        std::wstring cmd = L"\"" + exe.wstring() + L"\" --campaign \"" + jsonAbs.wstring() + L"\" " + std::to_wstring(chapterIdx);
                        STARTUPINFOW si{};
                        si.cb = sizeof(si);
                        PROCESS_INFORMATION pi{};
                        if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                           exe.parent_path().c_str(), &si, &pi)) {
                            CloseHandle(pi.hThread);
                            CloseHandle(pi.hProcess);
                            st.statusBanner = std::format("已在 GameClient 启动战役测试（从第 {} 章开始）", chapterIdx + 1);
                        } else {
                            st.statusBanner = std::format("启动 GameClient 失败 (错误码 {})", GetLastError());
                        }
                    }
#else
                    st.statusBanner = "当前平台暂不支持直接拉起 GameClient 进程";
#endif
                }
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("对话/机关/昼夜/存档", nullptr, storyTabFlags(5))) {
            if (ImGui::CollapsingHeader("NPC 多分支对话树", ImGuiTreeNodeFlags_DefaultOpen)) {
                if (ImGui::SmallButton("+ 新建对话树")) {
                    auto before = st.project.dialogues;
                    DialogueTreeDef d;
                    d.id = MakeUniqueId(st.project.dialogues, "dlg.custom_", [](const DialogueTreeDef& x) { return x.id; });
                    d.npcName = "新NPC";
                    d.nodes.push_back({"start", "新NPC", "欢迎来到艾泽拉斯，冒险者！", {{"再见", "", 0, "", "", false, "", "", "", 0, ""}}});
                    st.project.dialogues.push_back(std::move(d));
                    PushVectorEdit(st, "新建对话树", &st.project.dialogues, before);
                }
                static int dlgEditing = -1;
                static std::vector<DialogueTreeDef> dlgEditBefore;
                for (int di = 0; di < static_cast<int>(st.project.dialogues.size()); ++di) {
                    auto& d = st.project.dialogues[static_cast<std::size_t>(di)];
                    auto dlgsBefore = st.project.dialogues;
                    bool dlgDeact = false;
                    auto trackDlg = [&]() {
                        if (ImGui::IsItemActivated() && dlgEditing != di) { dlgEditing = di; dlgEditBefore = dlgsBefore; }
                        if (ImGui::IsItemDeactivatedAfterEdit()) dlgDeact = true;
                    };
                    ImGui::PushID(22000 + di);
                    if (ImGui::TreeNodeEx(std::format("{} ({}) — {} 节点", d.npcName, d.id, d.nodes.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                        if (EditorInputStdString("NPC 名称", d.npcName)) { st.projectDirty = true; } trackDlg();
                        if (EditorInputStdString("对话 ID", d.id)) { st.projectDirty = true; } trackDlg();
                        std::vector<std::string> nodeIds;
                        for (const auto& nd : d.nodes) nodeIds.push_back(nd.id);
                        ImGui::SetNextItemWidth(220);
                        if (DrawRefCombo(st, "起始节点", d.startNodeId, nodeIds, 220.0f, "(默认 start)"))
                            PushVectorEdit(st, "修改对话起始节点", &st.project.dialogues, dlgsBefore);
                        if (st.pieRunning && st.pieSim) {
                            ImGui::SameLine();
                            if (ImGui::SmallButton("试玩打开")) {
                                EntityHandle hh = st.pieSelectedUnits.empty() ? kInvalidEntity : *st.pieSelectedUnits.begin();
                                st.pieSim->openDialogue(hh, d.id);
                            }
                        }
                        if (ImGui::SmallButton("+ 添加节点")) {
                            DialogueNodeDef n;
                            n.id = MakeUniqueId(d.nodes, "node_", [](const DialogueNodeDef& x) { return x.id; });
                            n.speaker = d.npcName;
                            n.bodyText = "新的对话内容……";
                            d.nodes.push_back(std::move(n));
                            PushVectorEdit(st, "添加对话节点", &st.project.dialogues, dlgsBefore);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("删除对话树")) {
                            st.project.dialogues.erase(st.project.dialogues.begin() + di);
                            PushVectorEdit(st, "删除对话树", &st.project.dialogues, dlgsBefore);
                            ImGui::TreePop(); ImGui::PopID(); break;
                        }
                        ImGui::TextDisabled("节点跳转流程图（绿色=起始节点，黄箭头=任务/奖励分支，灰箭头=关闭对话；! 接取 ? 完成 金 奖励）");
                        DrawDialogueGraph(st, d, dlgsBefore);
                        static std::string s_nodeIdOld;
                        static std::vector<DialogueTreeDef> s_idRenameBefore;
                        for (int ni = 0; ni < static_cast<int>(d.nodes.size()); ++ni) {
                            auto& n = d.nodes[static_cast<std::size_t>(ni)];
                            ImGui::PushID(ni + 400);
                            ImGui::Separator();
                            const bool nodeSelected = !n.id.empty() && n.id == s_dialogueSelectedNodeId;
                            if (nodeSelected) {
                                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.86f, 0.35f, 1.0f));
                                ImGui::TextUnformatted("▶ 当前选中节点（流程图已定位）");
                                ImGui::PopStyleColor();
                                if (s_dialogueScrollToSelected) ImGui::SetScrollHereY(0.25f);
                            }
                            ImGui::SetNextItemWidth(150);
                            EditorInputStdString("节点 ID", n.id);
                            if (ImGui::IsItemActivated()) {
                                s_nodeIdOld = n.id;
                                s_idRenameBefore = st.project.dialogues;
                            }
                            if (ImGui::IsItemDeactivatedAfterEdit()) {
                                bool dup = false;
                                for (std::size_t k = 0; k < d.nodes.size(); ++k) {
                                    if (static_cast<int>(k) != ni && d.nodes[k].id == n.id) { dup = true; break; }
                                }
                                if (n.id.empty() || dup) {
                                    n.id = s_nodeIdOld;
                                    st.statusBanner = n.id.empty() ? "节点 ID 不能为空，已恢复原值"
                                                                   : ("节点 ID 与其它节点重复，已恢复: " + n.id);
                                } else if (n.id != s_nodeIdOld) {
                                    const std::string oldId = s_nodeIdOld;
                                    for (auto& nd : d.nodes)
                                        for (auto& ch : nd.choices)
                                            if (ch.nextNodeId == oldId) ch.nextNodeId = n.id;
                                    if (d.startNodeId == oldId) d.startNodeId = n.id;
                                    PushVectorEdit(st, "重命名对话节点", &st.project.dialogues, s_idRenameBefore);
                                    st.statusBanner = "已重命名节点 " + oldId + " → " + n.id + "（同步更新全部跳转与起始节点）";
                                }
                                s_dialogueSelectedNodeId = n.id;
                            }
                            if (ImGui::IsItemEdited()) st.projectDirty = true;
                            ImGui::SameLine();
                            ImGui::SetNextItemWidth(160);
                            if (EditorInputStdString("说话人", n.speaker)) { st.projectDirty = true; } trackDlg();
                            if (EditorInputStdStringMultiline("对话内容", n.bodyText, ImVec2(420, 40))) { st.projectDirty = true; } trackDlg();
                            for (int chi = 0; chi < static_cast<int>(n.choices.size()); ++chi) {
                                auto& ch = n.choices[static_cast<std::size_t>(chi)];
                                ImGui::PushID(chi + 700);
                                ImGui::SetNextItemWidth(260);
                                if (EditorInputStdString("选项文本", ch.text)) { st.projectDirty = true; } trackDlg();
                                ImGui::SameLine();
                                if (DrawRefCombo(st, "跳转节点", ch.nextNodeId, nodeIds, 170.0f, "(关闭对话)"))
                                    PushVectorEdit(st, "修改对话跳转节点", &st.project.dialogues, dlgsBefore);
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(70);
                                if (ImGui::InputInt("需等级", &ch.reqHeroLevel)) st.projectDirty = true; trackDlg();
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(90);
                                if (ImGui::InputInt("给金币", &ch.rewardGold)) st.projectDirty = true; trackDlg();
                                if (DrawRefCombo(st, "接取任务", ch.grantQuestId, QuestCandidates(st), 175.0f))
                                    PushVectorEdit(st, "修改对话接取任务", &st.project.dialogues, dlgsBefore);
                                ImGui::SameLine();
                                if (DrawRefCombo(st, "完成任务", ch.completeQuestId, QuestCandidates(st), 175.0f))
                                    PushVectorEdit(st, "修改对话完成任务", &st.project.dialogues, dlgsBefore);
                                ImGui::SameLine();
                                if (ImGui::SmallButton("删除选项")) {
                                    n.choices.erase(n.choices.begin() + chi);
                                    PushVectorEdit(st, "删除对话选项", &st.project.dialogues, dlgsBefore);
                                    ImGui::PopID(); break;
                                }
                                if (DrawRefCombo(st, "需物品", ch.reqItemId, ItemCandidates(st), 165.0f))
                                    PushVectorEdit(st, "修改对话需求物品", &st.project.dialogues, dlgsBefore);
                                ImGui::SameLine();
                                if (DrawRefCombo(st, "需任务", ch.reqQuestId, QuestCandidates(st), 165.0f))
                                    PushVectorEdit(st, "修改对话需求任务", &st.project.dialogues, dlgsBefore);
                                ImGui::SameLine();
                                if (ImGui::Checkbox("需已完成", &ch.reqQuestCompleted)) st.projectDirty = true; trackDlg();
                                if (DrawRefCombo(st, "赠与物品", ch.giveItemId, ItemCandidates(st), 165.0f))
                                    PushVectorEdit(st, "修改对话赠与物品", &st.project.dialogues, dlgsBefore);
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(160);
                                if (EditorInputStdString("Lua事件标签 (OnDialogueChoice)", ch.luaEventTag)) { st.projectDirty = true; } trackDlg();
                                HelpTooltip("选择该分支时作为 tag 触发 OnDialogueChoice 事件；不是节点跳转目标。");
                                ImGui::SameLine();
                                if (ImGui::Checkbox("奖励仅一次", &ch.once)) st.projectDirty = true; trackDlg();
                                ImGui::PopID();
                            }
                            if (ImGui::SmallButton("+ 添加选项")) {
                                n.choices.push_back({"新的选项", "", 0, "", "", false, "", "", "", 0, ""});
                                PushVectorEdit(st, "添加对话选项", &st.project.dialogues, dlgsBefore);
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("删除节点")) {
                                d.nodes.erase(d.nodes.begin() + ni);
                                PushVectorEdit(st, "删除对话节点", &st.project.dialogues, dlgsBefore);
                                ImGui::PopID(); break;
                            }
                            ImGui::PopID();
                        }
                        if (dlgDeact) {
                            PushVectorEdit(st, "修改对话树 " + d.id, &st.project.dialogues, dlgEditBefore);
                            dlgEditing = -1;
                        }
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
            }
            if (ImGui::CollapsingHeader("可交互场景物 (传送阵/宝箱/城门/泉水/PvP)")) {
                static int s_auxInterEditing = -1;
                static std::vector<InteractableDef> s_auxInterEditBefore;
                auto makeUniqueInterId = [&](const std::string& prefix) {
                    for (int suffix = static_cast<int>(st.project.interactables.size()) + 1;; ++suffix) {
                        std::string candidate = prefix + std::to_string(suffix);
                        bool taken = false;
                        for (const auto& e : st.project.interactables) {
                            if (e.id == candidate) { taken = true; break; }
                        }
                        if (!taken) return candidate;
                    }
                };
                if (ImGui::SmallButton("+ 传送阵")) {
                    auto before = st.project.interactables;
                    st.project.interactables.push_back({makeUniqueInterId("inter.wg_"), "新传送阵", InteractableKind::Waygate, {st.camera.target.x, st.camera.target.z}, {12.0f, 16.0f}, 1.4f, 9999, 9999, false, true, "", "", 0, 0});
                    PushVectorEdit(st, "新增传送阵", &st.project.interactables, before);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 宝箱")) {
                    auto before = st.project.interactables;
                    st.project.interactables.push_back({makeUniqueInterId("inter.chest_"), "秘宝箱", InteractableKind::DestructibleChest, {st.camera.target.x, st.camera.target.z}, {0, 0}, 1.3f, 150, 150, false, true, "loot.creep.common", "", 0, 0});
                    PushVectorEdit(st, "新增宝箱", &st.project.interactables, before);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 恢复泉水")) {
                    auto before = st.project.interactables;
                    st.project.interactables.push_back({makeUniqueInterId("inter.fnt_"), "生命泉水", InteractableKind::HealingFountain, {st.camera.target.x, st.camera.target.z}, {0, 0}, 3.0f, 9999, 9999, false, true, "", "", 35, 0});
                    PushVectorEdit(st, "新增恢复泉水", &st.project.interactables, before);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 城门")) {
                    auto before = st.project.interactables;
                    InteractableDef g{makeUniqueInterId("inter.gate_"), "坚固城门", InteractableKind::DestructibleGate, {st.camera.target.x, st.camera.target.z}, {0, 0}, 1.8f, 400, 400, false, true, "", "", 0, 0};
                    g.blocksPath = true;
                    st.project.interactables.push_back(std::move(g));
                    PushVectorEdit(st, "新增城门", &st.project.interactables, before);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 陷阱/开关")) {
                    auto before = st.project.interactables;
                    st.project.interactables.push_back({makeUniqueInterId("inter.trap_"), "踏板机关", InteractableKind::SwitchTrap, {st.camera.target.x, st.camera.target.z}, {0, 0}, 1.5f, 9999, 9999, false, true, "", "", 60.0f, 0});
                    PushVectorEdit(st, "新增陷阱开关", &st.project.interactables, before);
                }
                if (ImGui::SmallButton("+ 决斗旗帜 (PvP)")) {
                    auto before = st.project.interactables;
                    InteractableDef f;
                    f.id = makeUniqueInterId("pvp.duel_flag_");
                    f.name = "决斗旗帜";
                    f.kind = InteractableKind::DuelFlag;
                    f.pos = {st.camera.target.x, st.camera.target.z};
                    f.radius = std::clamp(st.project.pvpBalance.duelRadius, 6.0f, 48.0f);
                    f.hp = f.maxHp = 999999.0f;
                    f.active = true;
                    f.blocksPath = false;
                    f.blocksSight = false;
                    st.project.interactables.push_back(std::move(f));
                    PushVectorEdit(st, "新增决斗旗帜", &st.project.interactables, before);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 暗影之眼 (PvP)")) {
                    auto before = st.project.interactables;
                    InteractableDef c;
                    c.id = makeUniqueInterId("pvp.shadow_sight_");
                    c.name = "暗影之眼水晶";
                    c.kind = InteractableKind::ShadowSightCrystal;
                    c.pos = {st.camera.target.x, st.camera.target.z};
                    c.radius = 1.6f;
                    c.hp = c.maxHp = 999999.0f;
                    c.active = true;
                    c.blocksPath = false;
                    c.blocksSight = false;
                    st.project.interactables.push_back(std::move(c));
                    PushVectorEdit(st, "新增暗影之眼水晶", &st.project.interactables, before);
                }
                for (int ii = 0; ii < static_cast<int>(st.project.interactables.size()); ++ii) {
                    auto& in = st.project.interactables[static_cast<std::size_t>(ii)];
                    ImGui::PushID(6000 + ii);
                    ImGui::Text("%s (%s) @ (%.1f,%.1f)", in.name.c_str(), in.id.c_str(), in.pos.x, in.pos.y);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("展开/编辑")) {
                        ImGui::OpenPopup("##auxInterEditPopup");
                    }
                    if (ImGui::BeginPopup("##auxInterEditPopup")) {
                        auto inBefore = st.project.interactables;
                        auto commitInterVec = [&](const char* lbl) { PushVectorEdit(st, lbl, &st.project.interactables, inBefore); };
                        auto trackAuxI = [&]() {
                            if (ImGui::IsItemActivated() && s_auxInterEditing != ii) {
                                s_auxInterEditing = ii;
                                s_auxInterEditBefore = inBefore;
                            }
                            if (ImGui::IsItemDeactivatedAfterEdit() && s_auxInterEditing == ii) {
                                PushVectorEdit(st, "修改可交互场景物 " + in.id, &st.project.interactables, s_auxInterEditBefore);
                                s_auxInterEditing = -1;
                            }
                        };
                        if (EditorInputStdString("名称##auxInName", in.name)) st.projectDirty = true; trackAuxI();
                        ImGui::SetNextItemWidth(140);
                        if (ImGui::DragFloat2("位置##auxInPos", &in.pos.x, 0.1f)) st.projectDirty = true; trackAuxI();
                        ImGui::SameLine();
                        if (ImGui::SmallButton("在视口点选##auxInPosPick")) {
                            StartViewportWorldPick(st, "点击地面放置交互物 " + in.id, [&st, ii](const std::string&, float x, float y) {
                                EditorState* pst = &st;
                                if (ii < 0 || ii >= static_cast<int>(pst->project.interactables.size())) return;
                                const auto before = pst->project.interactables;
                                pst->project.interactables[static_cast<std::size_t>(ii)].pos = {x, y};
                                PushVectorEdit(*pst, "视口点选交互物位置", &pst->project.interactables, before);
                            });
                        }
                        if (in.kind == InteractableKind::Waygate) {
                            ImGui::SetNextItemWidth(140);
                            if (ImGui::DragFloat2("传送落点##auxInTgt", &in.targetPos.x, 0.1f)) st.projectDirty = true; trackAuxI();
                            ImGui::SameLine();
                            if (ImGui::SmallButton("点选落点##auxInTgtPick")) {
                                StartViewportWorldPick(st, "点击地面设置传送落点 " + in.id, [&st, ii](const std::string&, float x, float y) {
                                    if (ii < 0 || ii >= static_cast<int>(st.project.interactables.size())) return;
                                    const auto before = st.project.interactables;
                                    st.project.interactables[static_cast<std::size_t>(ii)].targetPos = {x, y};
                                    PushVectorEdit(st, "视口点选传送落点", &st.project.interactables, before);
                                });
                            }
                        }
                        if (ImGui::Checkbox("初始已摧毁(废墟)##auxInDestroyed", &in.destroyed)) st.projectDirty = true; trackAuxI();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(110);
                        if (ImGui::DragFloat("初始生命 HP##auxInHp", &in.hp, 1.0f, 0.0f, std::max(1.0f, in.maxHp), "%.0f")) st.projectDirty = true; trackAuxI();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(110);
                        if (ImGui::DragFloat("最大生命##auxInMaxHp", &in.maxHp, 1.0f, 1.0f, 999999.0f, "%.0f")) st.projectDirty = true; trackAuxI();
                        if (in.kind == InteractableKind::SwitchTrap || in.kind == InteractableKind::HealingFountain) {
                            ImGui::SetNextItemWidth(120);
                            if (ImGui::DragFloat("效果值##auxInEff", &in.effectValue, 1.0f, 0.0f, 10000.0f, "%.1f")) st.projectDirty = true; trackAuxI();
                        }
                        if (in.kind == InteractableKind::SwitchTrap || in.kind == InteractableKind::DestructibleGate) {
                            std::vector<std::string> links;
                            for (const auto& o : st.project.interactables) if (o.id != in.id) links.push_back(o.id);
                            if (DrawRefCombo(st, "linkedId 联动ID##auxInLink", in.linkedId, links, 200.0f)) commitInterVec("修改交互物联动 ID");
                        }
                        {
                            const float maxR = (in.kind == InteractableKind::DuelFlag) ? 48.0f : 8.0f;
                            const char* radLbl = (in.kind == InteractableKind::DuelFlag) ? "决斗圈半径(m)##auxInRad" : "半径(m)##auxInRad";
                            ImGui::SetNextItemWidth(130);
                            if (ImGui::DragFloat(radLbl, &in.radius, 0.1f, 0.35f, maxR, "%.1f")) st.projectDirty = true; trackAuxI();
                        }
                        if (ImGui::Checkbox("阻挡寻路##auxInBlkP", &in.blocksPath)) st.projectDirty = true; trackAuxI();
                        ImGui::SameLine();
                        if (ImGui::Checkbox("阻挡视野##auxInBlkS", &in.blocksSight)) st.projectDirty = true; trackAuxI();
                        ImGui::EndPopup();
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删")) {
                        auto before = st.project.interactables;
                        const std::string delId = in.id;
                        st.project.interactables.erase(st.project.interactables.begin() + ii);
                        if (st.selectedInteractableIdx == ii) st.selectedInteractableIdx = -1;
                        else if (st.selectedInteractableIdx > ii) --st.selectedInteractableIdx;
                        std::set<int> remappedSel;
                        for (int oldIdx : st.selectedInteractables) {
                            if (oldIdx < ii) remappedSel.insert(oldIdx);
                            else if (oldIdx > ii) remappedSel.insert(oldIdx - 1);
                        }
                        st.selectedInteractables = std::move(remappedSel);
                        if (st.selectedInteractableIdx >= static_cast<int>(st.project.interactables.size()))
                            st.selectedInteractableIdx = -1;
                        PushVectorEdit(st, "删除交互物 " + delId, &st.project.interactables, before);
                        ImGui::PopID(); break;
                    }
                    ImGui::PopID();
                }
            }
            if (ImGui::CollapsingHeader("野怪刷怪营地 (Creep Camps)")) {
                if (ImGui::SmallButton("+ 新建野怪营地")) {
                    auto before = st.project.creepCamps;
                    st.project.creepCamps.push_back({MakeUniqueId(st.project.creepCamps, "camp_", [](const CreepCampDef& x) { return x.id; }), "野怪营地", "unit.base.melee", 7, {st.camera.target.x, st.camera.target.z}, 2, 25.0f, 0.0f, {}, {}, 30, false});
                    PushVectorEdit(st, "新建野怪营地", &st.project.creepCamps, before);
                }
                static int campEditing = -1;
                static std::vector<CreepCampDef> campEditBefore;
                for (int ci = 0; ci < static_cast<int>(st.project.creepCamps.size()); ++ci) {
                    auto& cc = st.project.creepCamps[static_cast<std::size_t>(ci)];
                    auto campsBefore = st.project.creepCamps;
                    bool campDeact = false;
                    auto trackCamp = [&]() {
                        if (ImGui::IsItemActivated() && campEditing != ci) { campEditing = ci; campEditBefore = campsBefore; }
                        if (ImGui::IsItemDeactivatedAfterEdit()) campDeact = true;
                    };
                    ImGui::PushID(23000 + ci);
                    if (ImGui::TreeNodeEx(std::format("{} [{}] x{}", cc.name, cc.protoId, cc.maxAlive).c_str())) {
                        if (EditorInputStdString("营地 ID", cc.id)) { st.projectDirty = true; } trackCamp();
                        if (EditorInputStdString("名称", cc.name)) { st.projectDirty = true; } trackCamp();
                        if (DrawRefCombo(st, "单位原型", cc.protoId, UnitProtoCandidates(st), 250.0f, "(选择单位原型)"))
                            PushVectorEdit(st, "修改野怪营地单位原型", &st.project.creepCamps, campsBefore);
                        ImGui::SetNextItemWidth(90);
                        if (ImGui::InputInt("阵营", &cc.owner)) st.projectDirty = true; trackCamp();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(90);
                        if (ImGui::InputInt("最大存活", &cc.maxAlive)) { cc.maxAlive = std::max(1, cc.maxAlive); st.projectDirty = true; } trackCamp();
                        ImGui::SetNextItemWidth(120);
                        if (ImGui::InputInt("怪物等级(0=原型)", &cc.level)) { cc.level = std::max(0, cc.level); st.projectDirty = true; } trackCamp();
                        ImGui::SetNextItemWidth(120);
                        if (ImGui::DragFloat("重生秒", &cc.respawnSec, 0.5f, 0.0f, 600.0f, "%.1fs")) st.projectDirty = true; trackCamp();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(120);
                        if (ImGui::DragFloat("触发半径", &cc.triggerProximity, 0.5f, 0.0f, 100.0f, "%.1f")) st.projectDirty = true; trackCamp();
                        ImGui::SetNextItemWidth(120);
                        if (ImGui::DragFloat("散布半径", &cc.patrolRadius, 0.1f, 0.0f, 20.0f, "%.1f")) st.projectDirty = true; trackCamp();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("刷怪时围绕营地坐标的随机散布半径（0 = 默认 1.8m）");
                        ImGui::SetNextItemWidth(220);
                        if (ImGui::DragFloat2("营地坐标", &cc.pos.x, 0.25f)) st.projectDirty = true; trackCamp();
                        ImGui::SameLine();
                        if (ImGui::SmallButton("取镜头中心")) { cc.pos = {st.camera.target.x, st.camera.target.z}; PushVectorEdit(st, "营地坐标取镜头中心", &st.project.creepCamps, campsBefore); }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("视口点选##ccPosPick")) {
                            StartViewportWorldPick(st, "点击地面设置营地位置 " + cc.id, [&st, ci](const std::string&, float x, float y) {
                                if (ci < 0 || ci >= static_cast<int>(st.project.creepCamps.size())) return;
                                const auto before = st.project.creepCamps;
                                st.project.creepCamps[static_cast<std::size_t>(ci)].pos = {x, y};
                                PushVectorEdit(st, "视口点选营地位置", &st.project.creepCamps, before);
                            });
                        }
                        ImGui::TextDisabled("巡逻路径点 (%d):", static_cast<int>(cc.patrolWaypoints.size()));
                        ImGui::SameLine();
                        if (ImGui::SmallButton("+ 添加镜头中心")) {
                            cc.patrolWaypoints.push_back({st.camera.target.x, st.camera.target.z});
                            PushVectorEdit(st, "添加营地巡逻点", &st.project.creepCamps, campsBefore);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("在视口画营地巡逻路线")) {
                            StartMultiPointDraw(st, "绘制营地巡逻路线", [&st, ci](const std::vector<Vec2>& pts) {
                                if (ci < 0 || ci >= static_cast<int>(st.project.creepCamps.size())) return;
                                const auto before = st.project.creepCamps;
                                st.project.creepCamps[static_cast<std::size_t>(ci)].patrolWaypoints = pts;
                                PushVectorEdit(st, "视口绘制营地巡逻路线", &st.project.creepCamps, before);
                            });
                        }
                        if (!cc.patrolWaypoints.empty()) {
                            ImGui::SameLine();
                            if (ImGui::SmallButton("清空路径")) {
                                cc.patrolWaypoints.clear();
                                PushVectorEdit(st, "清空营地巡逻点", &st.project.creepCamps, campsBefore);
                            }
                            for (int wi = 0; wi < static_cast<int>(cc.patrolWaypoints.size()); ++wi) {
                                ImGui::PushID(wi + 900);
                                ImGui::SetNextItemWidth(180);
                                if (ImGui::DragFloat2(std::format("路径点 #{}", wi + 1).c_str(), &cc.patrolWaypoints[static_cast<std::size_t>(wi)].x, 0.25f))
                                    st.projectDirty = true;
                                trackCamp();
                                ImGui::SameLine();
                                if (ImGui::SmallButton("删##wp")) {
                                    cc.patrolWaypoints.erase(cc.patrolWaypoints.begin() + wi);
                                    PushVectorEdit(st, "删除营地巡逻点", &st.project.creepCamps, campsBefore);
                                    ImGui::PopID(); break;
                                }
                                ImGui::PopID();
                            }
                        }
                        if (ImGui::SmallButton("删除营地")) {
                            st.project.creepCamps.erase(st.project.creepCamps.begin() + ci);
                            PushVectorEdit(st, "删除野怪营地", &st.project.creepCamps, campsBefore);
                            ImGui::TreePop(); ImGui::PopID(); break;
                        }
                        if (campDeact) {
                            PushVectorEdit(st, "修改野怪营地 " + cc.id, &st.project.creepCamps, campEditBefore);
                            campEditing = -1;
                        }
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
            }
            if (ImGui::CollapsingHeader("刷怪波次 (Waves)")) {
                if (ImGui::SmallButton("+ 新建刷怪波次")) {
                    auto before = st.project.waves;
                    WaveDef w;
                    w.id = MakeUniqueId(st.project.waves, "wave_", [](const WaveDef& x) { return x.id; });
                    w.name = "进攻波次 " + std::to_string(st.project.waves.size() + 1);
                    w.spawnPos = {st.camera.target.x, st.camera.target.z};
                    w.targetPos = {st.camera.target.x, st.camera.target.z};
                    st.project.waves.push_back(std::move(w));
                    PushVectorEdit(st, "新建刷怪波次", &st.project.waves, before);
                }
                static int waveEditing = -1;
                static std::vector<WaveDef> waveEditBefore;
                for (int wi = 0; wi < static_cast<int>(st.project.waves.size()); ++wi) {
                    auto& w = st.project.waves[static_cast<std::size_t>(wi)];
                    auto wavesBefore = st.project.waves;
                    bool waveDeact = false;
                    auto trackW = [&]() {
                        if (ImGui::IsItemActivated() && waveEditing != wi) { waveEditing = wi; waveEditBefore = wavesBefore; }
                        if (ImGui::IsItemDeactivatedAfterEdit()) waveDeact = true;
                    };
                    ImGui::PushID(wi);
                    if (ImGui::TreeNodeEx(std::format("[{}] {} ({})", w.id, w.name, w.protoId).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                        if (EditorInputStdString("波次 ID", w.id)) { st.projectDirty = true; } trackW();
                        if (EditorInputStdString("名称", w.name)) { st.projectDirty = true; } trackW();
                        if (DrawRefCombo(st, "单位原型", w.protoId, UnitProtoCandidates(st), 250.0f, "(选择单位原型)"))
                            PushVectorEdit(st, "修改刷怪波次单位原型", &st.project.waves, wavesBefore);
                        if (ImGui::InputInt("阵营(7=中立敌对)", &w.owner)) st.projectDirty = true; trackW();
                        if (ImGui::InputInt("每波数量", &w.count)) st.projectDirty = true; trackW();
                        if (ImGui::InputInt("最大波数(0=无限)", &w.maxWaves)) st.projectDirty = true; trackW();
                        if (ImGui::DragFloat("首波延迟(s)", &w.firstDelaySec, 0.5f, 0.0f, 600.0f)) st.projectDirty = true; trackW();
                        if (ImGui::DragFloat("波次间隔(s)", &w.intervalSec, 0.5f, 0.5f, 600.0f)) st.projectDirty = true; trackW();
                        ImGui::SetNextItemWidth(220);
                        if (ImGui::DragFloat2("刷新点(x,y)", &w.spawnPos.x, 0.5f)) st.projectDirty = true; trackW();
                        ImGui::SameLine();
                        if (ImGui::SmallButton("取镜头中心##wSpawnCam")) {
                            w.spawnPos = {st.camera.target.x, st.camera.target.z};
                            PushVectorEdit(st, "波次刷新点取镜头中心", &st.project.waves, wavesBefore);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("聚焦##wSpawnFocus")) {
                            st.focusCameraOnWorld(w.spawnPos, 18.0f);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("视口点选##wSpawnPick")) {
                            StartViewportWorldPick(st, "点击地面设置波次刷新点 " + w.id, [&st, wi](const std::string&, float x, float y) {
                                if (wi < 0 || wi >= static_cast<int>(st.project.waves.size())) return;
                                const auto before = st.project.waves;
                                st.project.waves[static_cast<std::size_t>(wi)].spawnPos = {x, y};
                                PushVectorEdit(st, "视口点选波次刷新点", &st.project.waves, before);
                            });
                        }
                        ImGui::SetNextItemWidth(220);
                        if (ImGui::DragFloat2("进攻目标(x,y)", &w.targetPos.x, 0.5f)) st.projectDirty = true; trackW();
                        ImGui::SameLine();
                        if (ImGui::SmallButton("取镜头中心##wTargetCam")) {
                            w.targetPos = {st.camera.target.x, st.camera.target.z};
                            PushVectorEdit(st, "波次目标点取镜头中心", &st.project.waves, wavesBefore);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("聚焦##wTargetFocus")) {
                            st.focusCameraOnWorld(w.targetPos, 18.0f);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("视口点选##wTargetPick")) {
                            StartViewportWorldPick(st, "点击地面设置波次目标点 " + w.id, [&st, wi](const std::string&, float x, float y) {
                                if (wi < 0 || wi >= static_cast<int>(st.project.waves.size())) return;
                                const auto before = st.project.waves;
                                st.project.waves[static_cast<std::size_t>(wi)].targetPos = {x, y};
                                PushVectorEdit(st, "视口点选波次目标点", &st.project.waves, before);
                            });
                        }
                        {
                            std::vector<std::string> regionCands;
                            for (const auto& r : st.project.terrain.regions()) regionCands.push_back(r.id);
                            std::string tgtRegion = w.targetRegionId;
                            if (DrawRefCombo(st, "目标区域(优先于坐标)##wtreg", tgtRegion, regionCands, 220.0f, "(不使用区域)")) {
                                const WaveDef before = w;
                                w.targetRegionId = tgtRegion;
                                PushVectorEdit(st, "修改刷怪波次目标区域", &st.project.waves, wavesBefore);
                            }
                        }
                        if (ImGui::Checkbox("波次公告##wannounce", &w.announce)) {
                            PushVectorEdit(st, "切换刷怪波次公告", &st.project.waves, wavesBefore);
                        }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("勾选后每波刷新时在目标点显示浮动公告文字");
                        ImGui::TextDisabled("当前波次进度: %d", w.wavesSpawned);
                        if (ImGui::SmallButton("删除波次")) {
                            st.project.waves.erase(st.project.waves.begin() + wi);
                            PushVectorEdit(st, "删除刷怪波次", &st.project.waves, wavesBefore);
                            ImGui::TreePop(); ImGui::PopID(); break;
                        }
                        if (waveDeact) {
                            PushVectorEdit(st, "修改刷怪波次 " + w.id, &st.project.waves, waveEditBefore);
                            waveEditing = -1;
                        }
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
            }
            if (ImGui::CollapsingHeader("电脑玩家运营 AI (AI Players)")) {
                if (ImGui::SmallButton("+ 新建电脑玩家 AI")) {
                    auto before = st.project.aiPlayers;
                    AiPlayerDef ai;
                    ai.player = 2;
                    ai.trainOrder.push_back("unit.base.melee");
                    ai.attackTargetPos = {st.camera.target.x, st.camera.target.z};
                    st.project.aiPlayers.push_back(std::move(ai));
                    PushVectorEdit(st, "新建电脑玩家 AI", &st.project.aiPlayers, before);
                }
                int delAiIdx = -1;
                static int aiEditing = -1;
                static std::vector<AiPlayerDef> aiEditBefore;
                for (int ai_i = 0; ai_i < static_cast<int>(st.project.aiPlayers.size()); ++ai_i) {
                    auto& ai = st.project.aiPlayers[static_cast<std::size_t>(ai_i)];
                    auto aisBefore = st.project.aiPlayers;
                    bool aiDeact = false;
                    auto trackAi = [&]() {
                        if (ImGui::IsItemActivated() && aiEditing != ai_i) { aiEditing = ai_i; aiEditBefore = aisBefore; }
                        if (ImGui::IsItemDeactivatedAfterEdit()) aiDeact = true;
                    };
                    ImGui::PushID(1000 + ai_i);
                    if (ImGui::TreeNodeEx(std::format("玩家 {} ({}训练项)", ai.player, ai.trainOrder.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                        if (ImGui::InputInt("玩家编号(2-7)", &ai.player)) st.projectDirty = true; trackAi();
                        if (ImGui::Checkbox("启用", &ai.enabled)) st.projectDirty = true; trackAi();
                        if (ImGui::DragFloat("训练间隔(s)", &ai.trainIntervalSec, 0.5f, 0.5f, 300.0f)) st.projectDirty = true; trackAi();
                        if (ImGui::DragFloat("进攻间隔(s)", &ai.attackIntervalSec, 1.0f, 1.0f, 600.0f)) st.projectDirty = true; trackAi();
                        if (ImGui::InputInt("最大战斗单位数", &ai.maxCombatUnits)) st.projectDirty = true; trackAi();
                        static const char* kAiDiffNames[] = {"简单", "普通", "困难"};
                        ImGui::SetNextItemWidth(150);
                        int diff = std::clamp(ai.difficulty, 0, 2);
                        if (ImGui::Combo("难度", &diff, kAiDiffNames, IM_ARRAYSIZE(kAiDiffNames))) {
                            ai.difficulty = diff;
                            st.projectDirty = true;
                        } trackAi();
                        if (ImGui::DragFloat("建造间隔(s)", &ai.buildIntervalSec, 0.5f, 1.0f, 300.0f)) st.projectDirty = true; trackAi();
                        if (ImGui::DragFloat("侦查间隔(s)", &ai.scoutIntervalSec, 1.0f, 0.0f, 600.0f)) st.projectDirty = true; trackAi();
                        if (ImGui::SliderFloat("残血撤退比例", &ai.retreatHpPct, 0.0f, 0.8f, "%.2f")) st.projectDirty = true; trackAi();
                        ImGui::SeparatorText("扩张分矿（在远处金矿旁建造）");
                        {
                            std::vector<const ObjectRecord*> expandProtos;
                            for (const auto* rec : st.project.objectDb.listByKind("unit")) {
                                const auto sv = st.project.objectDb.resolveField(rec->id, "is_structure");
                                const bool* isStruct = std::get_if<bool>(&sv);
                                if (isStruct && *isStruct) expandProtos.push_back(rec);
                            }
                            std::string preview = ai.expandBuilding.empty() ? "（不扩张）" : ai.expandBuilding;
                            ImGui::SetNextItemWidth(260);
                            if (ImGui::BeginCombo("##expandProto", preview.c_str())) {
                                if (ImGui::Selectable("（不扩张）", ai.expandBuilding.empty())) {
                                    ai.expandBuilding.clear();
                                    ai.expandIntervalSec = 0.0f;
                                    st.projectDirty = true;
                                }
                                for (const auto* rec : expandProtos) {
                                    if (ImGui::Selectable(rec->id.c_str(), rec->id == ai.expandBuilding)) {
                                        ai.expandBuilding = rec->id;
                                        if (ai.expandIntervalSec <= 0.0f) ai.expandIntervalSec = 180.0f;
                                        st.projectDirty = true;
                                    }
                                }
                                ImGui::EndCombo();
                            } trackAi();
                            ImGui::SameLine();
                            ImGui::SetNextItemWidth(120);
                            if (ImGui::DragFloat("间隔(s)##expand", &ai.expandIntervalSec, 1.0f, 0.0f, 900.0f)) st.projectDirty = true; trackAi();
                        }
                        if (ImGui::Checkbox("英雄自动施法", &ai.heroAutoCast)) st.projectDirty = true; trackAi();
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(120);
                        if (ImGui::DragFloat("施法间隔(s)", &ai.heroCastIntervalSec, 0.5f, 1.0f, 120.0f)) st.projectDirty = true; trackAi();
                        ImGui::SeparatorText("建造顺序（按队列逐个建造）");
                        for (int bi = 0; bi < static_cast<int>(ai.buildOrder.size()); ++bi) {
                            ImGui::PushID(bi + 5000);
                            ImGui::Text("%d. %s", bi + 1, ai.buildOrder[static_cast<std::size_t>(bi)].c_str());
                            ImGui::SameLine();
                            if (ImGui::SmallButton("上移") && bi > 0) {
                                std::swap(ai.buildOrder[static_cast<std::size_t>(bi)], ai.buildOrder[static_cast<std::size_t>(bi - 1)]);
                                PushVectorEdit(st, "调整 AI 建造顺序", &st.project.aiPlayers, aisBefore);
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("移除")) {
                                ai.buildOrder.erase(ai.buildOrder.begin() + bi);
                                PushVectorEdit(st, "移除 AI 建造项", &st.project.aiPlayers, aisBefore);
                                ImGui::PopID();
                                break;
                            }
                            ImGui::PopID();
                        }
                        static int addBuildIdx = 0;
                        std::vector<const ObjectRecord*> structureProtos;
                        for (const auto* rec : st.project.objectDb.listByKind("unit")) {
                            const auto sv = st.project.objectDb.resolveField(rec->id, "is_structure");
                            const bool* isStruct = std::get_if<bool>(&sv);
                            if (isStruct && *isStruct) structureProtos.push_back(rec);
                        }
                        if (!structureProtos.empty()) {
                            if (addBuildIdx >= static_cast<int>(structureProtos.size())) addBuildIdx = 0;
                            ImGui::SetNextItemWidth(320);
                            std::string preview = structureProtos[static_cast<std::size_t>(addBuildIdx)]->id;
                            if (ImGui::BeginCombo("##addBuild", preview.c_str())) {
                                for (int bi = 0; bi < static_cast<int>(structureProtos.size()); ++bi) {
                                    if (ImGui::Selectable(structureProtos[static_cast<std::size_t>(bi)]->id.c_str(), bi == addBuildIdx)) addBuildIdx = bi;
                                }
                                ImGui::EndCombo();
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("+ 加入建造顺序")) {
                                ai.buildOrder.push_back(structureProtos[static_cast<std::size_t>(addBuildIdx)]->id);
                                PushVectorEdit(st, "添加 AI 建造项", &st.project.aiPlayers, aisBefore);
                            }
                        }
                        if (ImGui::DragFloat2("进攻目标(x,y)", &ai.attackTargetPos.x, 0.5f)) st.projectDirty = true; trackAi();
                        ImGui::TextColored({0.55f, 0.9f, 1.0f, 1.0f}, "训练序列 (%zu)", ai.trainOrder.size());
                        for (int oi = 0; oi < static_cast<int>(ai.trainOrder.size()); ++oi) {
                            ImGui::PushID(oi + 900);
                            ImGui::Text("%d. %s", oi + 1, ai.trainOrder[static_cast<std::size_t>(oi)].c_str());
                            ImGui::SameLine();
                            if (ImGui::SmallButton("上移") && oi > 0) {
                                std::swap(ai.trainOrder[static_cast<std::size_t>(oi)], ai.trainOrder[static_cast<std::size_t>(oi - 1)]);
                                PushVectorEdit(st, "调整 AI 训练顺序", &st.project.aiPlayers, aisBefore);
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("移除")) {
                                ai.trainOrder.erase(ai.trainOrder.begin() + oi);
                                PushVectorEdit(st, "移除 AI 训练单位", &st.project.aiPlayers, aisBefore);
                                ImGui::PopID(); break;
                            }
                            ImGui::PopID();
                        }
                        ImGui::SetNextItemWidth(320);
                        static int addTrainIdx = 0;
                        std::vector<const ObjectRecord*> unitProtos;
                        for (const auto* rec : st.project.objectDb.listByKind("unit")) unitProtos.push_back(rec);
                        if (!unitProtos.empty()) {
                            if (addTrainIdx >= static_cast<int>(unitProtos.size())) addTrainIdx = 0;
                            std::string preview = unitProtos[static_cast<std::size_t>(addTrainIdx)]->id;
                            if (ImGui::BeginCombo("##addTrain", preview.c_str())) {
                                for (int ui = 0; ui < static_cast<int>(unitProtos.size()); ++ui) {
                                    if (ImGui::Selectable(unitProtos[static_cast<std::size_t>(ui)]->id.c_str(), ui == addTrainIdx)) addTrainIdx = ui;
                                }
                                ImGui::EndCombo();
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("+ 加入训练序列")) {
                                ai.trainOrder.push_back(unitProtos[static_cast<std::size_t>(addTrainIdx)]->id);
                                PushVectorEdit(st, "添加 AI 训练单位", &st.project.aiPlayers, aisBefore);
                            }
                        }
                        ImGui::SeparatorText("兵种配比（可选，优先于训练序列）");
                        for (int ci = 0; ci < static_cast<int>(ai.composition.size()); ++ci) {
                            auto& cw = ai.composition[static_cast<std::size_t>(ci)];
                            ImGui::PushID(ci + 15000);
                            ImGui::SetNextItemWidth(260);
                            std::string preview = cw.unit.empty() ? "（选择单位）" : cw.unit;
                            if (ImGui::BeginCombo("##compUnit", preview.c_str())) {
                                for (const auto* rec : st.project.objectDb.listByKind("unit")) {
                                    if (ImGui::Selectable(rec->id.c_str(), rec->id == cw.unit)) {
                                        cw.unit = rec->id;
                                        st.projectDirty = true;
                                    }
                                }
                                ImGui::EndCombo();
                            } trackAi();
                            ImGui::SameLine();
                            ImGui::SetNextItemWidth(110);
                            if (ImGui::DragFloat("权重##comp", &cw.weight, 0.1f, 0.1f, 12.0f, "%.1f")) st.projectDirty = true; trackAi();
                            ImGui::SameLine();
                            if (ImGui::SmallButton("移除##comp")) {
                                ai.composition.erase(ai.composition.begin() + ci);
                                PushVectorEdit(st, "移除 AI 兵种配比", &st.project.aiPlayers, aisBefore);
                                ImGui::PopID();
                                break;
                            }
                            ImGui::PopID();
                        }
                        {
                            static int addCompIdx = 0;
                            std::vector<const ObjectRecord*> compProtos;
                            for (const auto* rec : st.project.objectDb.listByKind("unit")) compProtos.push_back(rec);
                            if (!compProtos.empty()) {
                                if (addCompIdx >= static_cast<int>(compProtos.size())) addCompIdx = 0;
                                ImGui::SetNextItemWidth(260);
                                std::string preview = compProtos[static_cast<std::size_t>(addCompIdx)]->id;
                                if (ImGui::BeginCombo("##addComp", preview.c_str())) {
                                    for (int ci = 0; ci < static_cast<int>(compProtos.size()); ++ci) {
                                        if (ImGui::Selectable(compProtos[static_cast<std::size_t>(ci)]->id.c_str(), ci == addCompIdx)) addCompIdx = ci;
                                    }
                                    ImGui::EndCombo();
                                }
                                ImGui::SameLine();
                                if (ImGui::SmallButton("+ 加入配比")) {
                                    AiUnitWeight cw;
                                    cw.unit = compProtos[static_cast<std::size_t>(addCompIdx)]->id;
                                    cw.weight = 1.0f;
                                    ai.composition.push_back(std::move(cw));
                                    PushVectorEdit(st, "添加 AI 兵种配比", &st.project.aiPlayers, aisBefore);
                                }
                            }
                        }
                        ImGui::SeparatorText("可视化 AI 规则（条件 → 动作）");
                        static const char* kAiCondNames[] = {"总是", "金币至少", "木材至少", "战斗单位至少", "英雄等级至少", "基地附近有敌人"};
                        static const char* kAiActNames[] = {"训练单位", "进攻移动", "研究科技", "设置进攻目标", "建造建筑"};
                        int delRuleIdx = -1;
                        for (int ri = 0; ri < static_cast<int>(ai.rules.size()); ++ri) {
                            auto& rule = ai.rules[static_cast<std::size_t>(ri)];
                            ImGui::PushID(ri + 7000);
                            if (ImGui::Checkbox("启用##rule", &rule.enabled)) st.projectDirty = true; trackAi();
                            ImGui::SameLine();
                            ImGui::SetNextItemWidth(150);
                            int cond = static_cast<int>(rule.condition);
                            if (ImGui::Combo("条件##rule", &cond, kAiCondNames, IM_ARRAYSIZE(kAiCondNames))) {
                                rule.condition = static_cast<AiConditionKind>(cond);
                                st.projectDirty = true;
                            } trackAi();
                            if (rule.condition != AiConditionKind::Always && rule.condition != AiConditionKind::EnemyNearBase) {
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(90);
                                if (ImGui::DragFloat("阈值##rule", &rule.threshold, 1.0f, 0.0f, 100000.0f)) st.projectDirty = true; trackAi();
                            }
                            ImGui::SetNextItemWidth(150);
                            int act = static_cast<int>(rule.action);
                            if (ImGui::Combo("动作##rule", &act, kAiActNames, IM_ARRAYSIZE(kAiActNames))) {
                                rule.action = static_cast<AiActionKind>(act);
                                st.projectDirty = true;
                            } trackAi();
                            if (rule.action == AiActionKind::TrainUnit || rule.action == AiActionKind::ResearchUpgrade ||
                                rule.action == AiActionKind::BuildStructure) {
                                const char* kind = rule.action == AiActionKind::ResearchUpgrade ? "upgrade" : "unit";
                                std::string preview = rule.param.empty() ? "（选择对象）" : rule.param;
                                ImGui::SetNextItemWidth(260);
                                if (ImGui::BeginCombo("对象##rule", preview.c_str())) {
                                    for (const auto* rec : st.project.objectDb.listByKind(kind)) {
                                        if (rule.action == AiActionKind::BuildStructure) {
                                            const auto sv = st.project.objectDb.resolveField(rec->id, "is_structure");
                                            const bool* isStruct = std::get_if<bool>(&sv);
                                            if (!isStruct || !*isStruct) continue;
                                        }
                                        if (ImGui::Selectable(rec->id.c_str(), rec->id == rule.param)) {
                                            rule.param = rec->id;
                                            st.projectDirty = true;
                                        }
                                    }
                                    ImGui::EndCombo();
                                } trackAi();
                            }
                            if (rule.action == AiActionKind::AttackMove || rule.action == AiActionKind::SetAttackTarget) {
                                ImGui::SetNextItemWidth(220);
                                if (ImGui::DragFloat2("目标(x,y)##rule", &rule.target.x, 0.5f)) st.projectDirty = true; trackAi();
                            }
                            ImGui::SetNextItemWidth(120);
                            if (ImGui::DragFloat("冷却(s)##rule", &rule.cooldownSec, 0.5f, 0.5f, 600.0f)) st.projectDirty = true; trackAi();
                            ImGui::SameLine();
                            if (ImGui::SmallButton("删除规则")) delRuleIdx = ri;
                            ImGui::PopID();
                        }
                        if (delRuleIdx >= 0) {
                            ai.rules.erase(ai.rules.begin() + delRuleIdx);
                            PushVectorEdit(st, "删除 AI 规则", &st.project.aiPlayers, aisBefore);
                        }
                        if (ImGui::SmallButton("+ 添加 AI 规则")) {
                            AiRule rule;
                            rule.param = "unit.base.melee";
                            ai.rules.push_back(std::move(rule));
                            PushVectorEdit(st, "添加 AI 规则", &st.project.aiPlayers, aisBefore);
                        }
                        if (ImGui::SmallButton("删除该玩家 AI")) delAiIdx = ai_i;
                        if (aiDeact) {
                            PushVectorEdit(st, "修改电脑玩家 AI", &st.project.aiPlayers, aiEditBefore);
                            aiEditing = -1;
                        }
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
                if (delAiIdx >= 0) {
                    auto before = st.project.aiPlayers;
                    st.project.aiPlayers.erase(st.project.aiPlayers.begin() + delAiIdx);
                    PushVectorEdit(st, "删除电脑玩家 AI", &st.project.aiPlayers, before);
                }
            }
            if (ImGui::CollapsingHeader("区域背景音乐 (BGM Zones)")) {
                const std::vector<BgmZoneDef> bgmFrameBefore = st.project.bgmZones;
                static ImGuiID bgmEditItem = 0;
                static std::vector<BgmZoneDef> bgmEditBefore;
                auto commitBgmEdit = [&](const std::vector<BgmZoneDef>& before, const std::vector<BgmZoneDef>& after) {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "修改 BGM 区域",
                        [&st, after]() { st.project.bgmZones = after; st.projectDirty = true; },
                        [&st, before]() { st.project.bgmZones = before; st.projectDirty = true; }));
                    st.projectDirty = true;
                };
                auto trackBgm = [&]() {
                    TrackImGuiWidgetEdit(bgmEditItem, bgmEditBefore, bgmFrameBefore, st.project.bgmZones, commitBgmEdit);
                };
                auto flushBgmPending = [&]() {
                    if (bgmEditItem != 0) {
                        commitBgmEdit(bgmEditBefore, st.project.bgmZones);
                        bgmEditItem = 0;
                    }
                };
                if (ImGui::SmallButton("+ 新建 BGM 区域")) {
                    flushBgmPending();
                    auto before = st.project.bgmZones;
                    BgmZoneDef bz;
                    bz.regionId = st.project.terrain.regions().empty() ? "" : st.project.terrain.regions().front().id;
                    bz.bgmTrack = "town_peace";
                    st.project.bgmZones.push_back(bz);
                    PushVectorEdit(st, "新建 BGM 区域", &st.project.bgmZones, before);
                }
                for (int bi = 0; bi < static_cast<int>(st.project.bgmZones.size()); ++bi) {
                    auto& bz = st.project.bgmZones[static_cast<std::size_t>(bi)];
                    ImGui::PushID(24000 + bi);
                    auto before = st.project.bgmZones;
                    bool comboChanged = false;
                    if (!st.project.terrain.regions().empty()) {
                        std::string preview = bz.regionId.empty() ? "(选择区域)" : bz.regionId;
                        ImGui::SetNextItemWidth(200);
                        if (ImGui::BeginCombo("区域", preview.c_str())) {
                            for (const auto& r : st.project.terrain.regions()) {
                                if (ImGui::Selectable((r.name + "##" + r.id).c_str(), bz.regionId == r.id)) {
                                    flushBgmPending();
                                    bz.regionId = r.id;
                                    comboChanged = true;
                                }
                            }
                            ImGui::EndCombo();
                        }
                    } else {
                        if (EditorInputStdString("区域ID", bz.regionId)) st.projectDirty = true; trackBgm();
                    }
                    ImGui::SameLine();
                    static const std::vector<std::string> kBuiltinTracks = {
                        "town_peace", "battle_epic", "boss_dread", "night_ambient", "victory_fanfare"};
                    std::vector<std::string> trackOpts = kBuiltinTracks;
                    for (const auto* srec : st.project.objectDb.listByKind("sound")) {
                        auto clipVal = st.project.objectDb.resolveField(srec->id, "clip_id");
                        if (auto* clip = std::get_if<std::string>(&clipVal); clip && !clip->empty()) {
                            if (std::find(trackOpts.begin(), trackOpts.end(), *clip) == trackOpts.end())
                                trackOpts.push_back(*clip);
                        }
                    }
                    for (const auto& clip : st.audio.listClipIds()) {
                        if (!clip.empty() && std::find(trackOpts.begin(), trackOpts.end(), clip) == trackOpts.end())
                            trackOpts.push_back(clip);
                    }
                    int trackIdx = 0;
                    for (int t = 0; t < static_cast<int>(trackOpts.size()); ++t)
                        if (bz.bgmTrack == trackOpts[static_cast<std::size_t>(t)]) trackIdx = t;
                    ImGui::SetNextItemWidth(180);
                    if (ImGui::BeginCombo("曲目", trackOpts[static_cast<std::size_t>(trackIdx)].c_str())) {
                        for (int t = 0; t < static_cast<int>(trackOpts.size()); ++t) {
                            if (ImGui::Selectable(trackOpts[static_cast<std::size_t>(t)].c_str(), t == trackIdx)) {
                                flushBgmPending();
                                bz.bgmTrack = trackOpts[static_cast<std::size_t>(t)];
                                comboChanged = true;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    std::vector<std::string> nightOpts;
                    nightOpts.push_back("(夜间沿用日间曲目)");
                    nightOpts.insert(nightOpts.end(), trackOpts.begin(), trackOpts.end());
                    int nightIdx = 0;
                    for (int t = 1; t < static_cast<int>(nightOpts.size()); ++t)
                        if (bz.nightTrack == nightOpts[static_cast<std::size_t>(t)]) nightIdx = t;
                    ImGui::SetNextItemWidth(180);
                    if (ImGui::BeginCombo("夜间曲目", nightOpts[static_cast<std::size_t>(nightIdx)].c_str())) {
                        for (int t = 0; t < static_cast<int>(nightOpts.size()); ++t) {
                            if (ImGui::Selectable(nightOpts[static_cast<std::size_t>(t)].c_str(), t == nightIdx)) {
                                flushBgmPending();
                                bz.nightTrack = (t == 0) ? std::string{} : nightOpts[static_cast<std::size_t>(t)];
                                comboChanged = true;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(110);
                    if (ImGui::SliderInt("优先级", &bz.priority, 0, 10)) st.projectDirty = true; trackBgm();
                    {
                        ImGui::TextDisabled("播放列表 (%d 首，优先于单曲):", static_cast<int>(bz.playlist.size()));
                        ImGui::SameLine();
                        if (ImGui::SmallButton("+ 添加曲目##pladd")) {
                            flushBgmPending();
                            bz.playlist.push_back(bz.bgmTrack.empty() ? trackOpts.front() : bz.bgmTrack);
                            st.projectDirty = true;
                            PushVectorEdit(st, "添加 BGM 播放列表曲目", &st.project.bgmZones, before);
                        }
                        for (int pi = 0; pi < static_cast<int>(bz.playlist.size()); ++pi) {
                            ImGui::PushID(4500 + pi);
                            std::string curTrack = bz.playlist[static_cast<std::size_t>(pi)];
                            ImGui::SetNextItemWidth(220);
                            if (ImGui::BeginCombo("##plpick", curTrack.c_str())) {
                                for (const auto& t : trackOpts) {
                                    if (ImGui::Selectable(t.c_str(), t == curTrack)) {
                                        flushBgmPending();
                                        bz.playlist[static_cast<std::size_t>(pi)] = t;
                                        st.projectDirty = true;
                                        PushVectorEdit(st, "修改 BGM 播放列表曲目", &st.project.bgmZones, before);
                                    }
                                }
                                ImGui::EndCombo();
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("删##pldel")) {
                                flushBgmPending();
                                bz.playlist.erase(bz.playlist.begin() + pi);
                                st.projectDirty = true;
                                PushVectorEdit(st, "删除 BGM 播放列表曲目", &st.project.bgmZones, before);
                                ImGui::PopID();
                                break;
                            }
                            ImGui::PopID();
                        }
                        ImGui::SetNextItemWidth(110);
                        if (ImGui::DragFloat("每曲秒数", &bz.trackSeconds, 1.0f, 15.0f, 600.0f, "%.0fs")) st.projectDirty = true; trackBgm();
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("▶ 试听")) st.audio.setBgmTrack(bz.bgmTrack);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删除")) {
                        flushBgmPending();
                        st.project.bgmZones.erase(st.project.bgmZones.begin() + bi);
                        PushVectorEdit(st, "删除 BGM 区域", &st.project.bgmZones, before);
                        ImGui::PopID(); break;
                    }
                    if (comboChanged) PushVectorEdit(st, "修改 BGM 区域", &st.project.bgmZones, before);
                    ImGui::PopID();
                }
            }
            if (ImGui::CollapsingHeader("导航桥接 (Nav Bridges)")) {
                ImGui::TextDisabled("用于连接不同层高/悬崖的可通行桥接，运行时重建导航网格");
                const std::vector<NavBridgeLink> navFrameBefore = st.project.navBridges;
                static ImGuiID navEditItem = 0;
                static std::vector<NavBridgeLink> navEditBefore;
                auto commitNavEdit = [&](const std::vector<NavBridgeLink>& before, const std::vector<NavBridgeLink>& after) {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "修改导航桥",
                        [&st, after]() { st.project.navBridges = after; st.projectDirty = true; },
                        [&st, before]() { st.project.navBridges = before; st.projectDirty = true; }));
                    st.projectDirty = true;
                };
                auto trackNav = [&]() {
                    TrackImGuiWidgetEdit(navEditItem, navEditBefore, navFrameBefore, st.project.navBridges, commitNavEdit);
                };
                auto flushNavPending = [&]() {
                    if (navEditItem != 0) {
                        commitNavEdit(navEditBefore, st.project.navBridges);
                        navEditItem = 0;
                    }
                };
                if (ImGui::SmallButton("+ 新建导航桥")) {
                    flushNavPending();
                    auto before = st.project.navBridges;
                    NavBridgeLink nl;
                    nl.fromPos = {st.camera.target.x, st.camera.target.z};
                    nl.toPos = {st.camera.target.x + 6.0f, st.camera.target.z};
                    nl.fromLayer = 0;
                    nl.toLayer = 1;
                    nl.width = 2.0f;
                    nl.bidirectional = true;
                    st.project.navBridges.push_back(nl);
                    PushVectorEdit(st, "新建导航桥", &st.project.navBridges, before);
                }
                for (int ni = 0; ni < static_cast<int>(st.project.navBridges.size()); ++ni) {
                    auto& nl = st.project.navBridges[static_cast<std::size_t>(ni)];
                    auto before = st.project.navBridges;
                    ImGui::PushID(25000 + ni);
                    ImGui::SetNextItemWidth(180);
                    if (ImGui::DragFloat2("起点", &nl.fromPos.x, 0.25f)) st.projectDirty = true; trackNav();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(180);
                    if (ImGui::DragFloat2("终点", &nl.toPos.x, 0.25f)) st.projectDirty = true; trackNav();
                    int fl = nl.fromLayer, tl = nl.toLayer;
                    ImGui::SetNextItemWidth(70);
                    if (ImGui::InputInt("起点层", &fl)) { nl.fromLayer = static_cast<uint8_t>(std::clamp(fl, 0, 4)); st.projectDirty = true; } trackNav();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(70);
                    if (ImGui::InputInt("终点层", &tl)) { nl.toLayer = static_cast<uint8_t>(std::clamp(tl, 0, 4)); st.projectDirty = true; } trackNav();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(90);
                    if (ImGui::DragFloat("宽度", &nl.width, 0.1f, 0.5f, 12.0f, "%.1f")) st.projectDirty = true; trackNav();
                    ImGui::SameLine();
                    if (ImGui::Checkbox("双向", &nl.bidirectional)) st.projectDirty = true; trackNav();
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删除")) {
                        flushNavPending();
                        st.project.navBridges.erase(st.project.navBridges.begin() + ni);
                        PushVectorEdit(st, "删除导航桥", &st.project.navBridges, before);
                        ImGui::PopID(); break;
                    }
                    ImGui::PopID();
                }
            }
            if (st.pieRunning && st.pieSim && ImGui::CollapsingHeader("试玩环境：昼夜/天气/存档", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Text("游戏时钟: %.1f 时 (%s)", st.pieSim->getTimeOfDay(), st.pieSim->isNightTime() ? "夜晚" : "白天");
                if (ImGui::SmallButton("白天(10:00)")) st.pieSim->setTimeOfDay(10.0f);
                ImGui::SameLine();
                if (ImGui::SmallButton("黑夜(21:00)")) st.pieSim->setTimeOfDay(21.0f);
                ImGui::SameLine();
                if (ImGui::SmallButton("晴")) st.pieSim->setWeather("clear");
                ImGui::SameLine();
                if (ImGui::SmallButton("雨")) st.pieSim->setWeather("rain");
                ImGui::SameLine();
                if (ImGui::SmallButton("雪")) st.pieSim->setWeather("snow");
                ImGui::SameLine();
                if (ImGui::SmallButton("雾")) st.pieSim->setWeather("fog");

                auto savePath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "hero_progress.wsave";
                if (ImGui::SmallButton("保存RPG存档 (.wsave)")) {
                    std::string err;
                    if (st.pieSim->saveRpgToFile(savePath, 1, &err)) {
                        st.statusBanner = "已保存 RPG 角色存档至 hero_progress.wsave";
                        s_pieSaveDlgTitle = "存档成功";
                        s_pieSaveDlgBody = std::format("试玩角色进度已成功保存。\n\n英雄等级：Lv.{}\n保存位置：{}",
                                                       st.pieSim->getHeroLevel(st.pieSim->getMainHero(1)), savePath.string());
                    } else {
                        s_pieSaveDlgTitle = "存档失败";
                        s_pieSaveDlgBody = "保存角色进度时出错：\n" + (err.empty() ? std::string("未知错误") : err);
                    }
                    s_pieOpenSaveDlg = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("读取RPG存档 (.wsave)")) {
                    std::string err;
                    if (st.pieSim->loadRpgFromFile(savePath, 1, &err)) {
                        st.statusBanner = "已读取 RPG 角色存档!";
                        s_pieSaveDlgTitle = "读取成功";
                        s_pieSaveDlgBody = std::format("已成功读取试玩角色存档。\n\n英雄等级：Lv.{}\n存档文件：{}",
                                                       st.pieSim->getHeroLevel(st.pieSim->getMainHero(1)), savePath.string());
                    } else {
                        s_pieSaveDlgTitle = "读取失败";
                        s_pieSaveDlgBody = "读取角色存档失败：\n" + (err.empty() ? std::string("未知错误") : err) +
                                           "\n\n存档不存在或已损坏时，请先保存。";
                    }
                    s_pieOpenSaveDlg = true;
                }
            }
            ImGui::EndTabItem();
        }

        // 6b. Tech-tree dependency graph + per-player tech availability
        if (ImGui::BeginTabItem("科技树与可用性", nullptr, storyTabFlags(6))) {
            auto splitCsv = [](const std::string& s) {
                std::vector<std::string> out;
                std::stringstream ss(s);
                std::string item;
                while (std::getline(ss, item, ',')) {
                    const auto b = item.find_first_not_of(" \t");
                    const auto e = item.find_last_not_of(" \t");
                    if (b != std::string::npos) out.push_back(item.substr(b, e - b + 1));
                }
                return out;
            };
            auto joinCsv = [](const std::vector<std::string>& items) {
                std::string s;
                for (const auto& it : items) {
                    if (it.empty()) continue;
                    if (!s.empty()) s += ",";
                    s += it;
                }
                return s;
            };
            auto protoDisplayName = [&](const std::string& oid) {
                auto v = st.project.objectDb.resolveField(oid, "name_key");
                std::string disp = std::holds_alternative<std::string>(v) ? st.project.objectDb.stringTable().lookup(std::get<std::string>(v)) : std::string();
                return disp.empty() ? oid : (disp + " [" + oid + "]");
            };
            auto commitObjectCsv = [&](const std::string& oid, const std::string& key, const std::string& newCsv, const char* label) {
                const FieldValue oldVal = st.project.objectDb.resolveField(oid, key);
                const bool hadOverride = st.project.objectDb.isFieldOverridden(oid, key);
                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                    label,
                    [&st, oid, key, newCsv]() { st.project.objectDb.setField(oid, key, newCsv); st.projectDirty = true; },
                    [&st, oid, key, oldVal, hadOverride]() {
                        if (hadOverride) st.project.objectDb.setField(oid, key, oldVal);
                        else st.project.objectDb.resetFieldToDefault(oid, key);
                        st.projectDirty = true;
                    }));
            };

            if (ImGui::CollapsingHeader("可视化科技依赖关系图（requires_buildings / requires_upgrades）", ImGuiTreeNodeFlags_DefaultOpen)) {
                std::vector<std::string> nodeIds;
                std::unordered_map<std::string, std::vector<std::pair<std::string, bool>>> deps; // id -> (reqId, isUpgrade)
                std::unordered_map<std::string, bool> isUpgradeMap, hasMissingOrCycle;
                for (const char* kind : {"unit", "upgrade"}) {
                    for (const auto* rec : st.project.objectDb.listByKind(kind)) {
                        const FieldValue bv = st.project.objectDb.resolveField(rec->id, "requires_buildings");
                        const std::string b = std::get_if<std::string>(&bv) ? *std::get_if<std::string>(&bv) : std::string();
                        const FieldValue uv = st.project.objectDb.resolveField(rec->id, "requires_upgrades");
                        const std::string u = std::get_if<std::string>(&uv) ? std::get<std::string>(uv) : std::string();
                        if (splitCsv(b).empty() && splitCsv(u).empty()) continue;
                        nodeIds.push_back(rec->id);
                        isUpgradeMap[rec->id] = (rec->kind == "upgrade");
                    }
                }
                std::unordered_map<std::string, bool> inGraph;
                for (const auto& id : nodeIds) inGraph[id] = true;
                for (const auto& id : nodeIds) {
                    auto getStr = [&](const char* fk) {
                        const FieldValue v = st.project.objectDb.resolveField(id, fk);
                        return std::get_if<std::string>(&v) ? *std::get_if<std::string>(&v) : std::string();
                    };
                    for (const auto& tok : splitCsv(getStr("requires_buildings"))) {
                        deps[id].emplace_back(tok, false);
                        if (!st.project.objectDb.find(tok) || !inGraph.count(tok)) hasMissingOrCycle[id] = true;
                    }
                    for (const auto& tok : splitCsv(getStr("requires_upgrades"))) {
                        std::string pid = tok;
                        const auto sep = pid.find_first_of(":@");
                        if (sep != std::string::npos) pid = pid.substr(0, sep);
                        deps[id].emplace_back(pid, true);
                        if (!st.project.objectDb.find(pid) || !inGraph.count(pid)) hasMissingOrCycle[id] = true;
                    }
                }
                // Topological depth (cycles broken safely with visited-in-stack set).
                std::unordered_map<std::string, int> memoDepth;
                std::unordered_map<std::string, bool> inStack;
                std::function<int(const std::string&)> calcDepth = [&](const std::string& id) -> int {
                    auto mit = memoDepth.find(id);
                    if (mit != memoDepth.end()) return mit->second;
                    if (inStack[id]) {
                        hasMissingOrCycle[id] = true;
                        for (const auto& d : deps[id]) if (inStack[d.first]) hasMissingOrCycle[d.first] = true;
                        return 0;
                    }
                    inStack[id] = true;
                    int best = 0;
                    for (const auto& d : deps[id]) {
                        if (!inGraph.count(d.first)) continue;
                        best = std::max(best, calcDepth(d.first) + 1);
                    }
                    inStack[id] = false;
                    memoDepth[id] = std::min(best, 16);
                    return memoDepth[id];
                };
                int maxDepth = 0;
                for (const auto& id : nodeIds) maxDepth = std::max(maxDepth, calcDepth(id));
                std::vector<std::vector<std::string>> cols(static_cast<std::size_t>(maxDepth + 1));
                for (const auto& id : nodeIds) cols[static_cast<std::size_t>(memoDepth[id])].push_back(id);

                constexpr float kTW = 210.0f, kTH = 44.0f, kStepX = 255.0f, kStepY = 60.0f;
                std::unordered_map<std::string, ImVec2> posMap;
                int maxRows = 1;
                for (std::size_t c = 0; c < cols.size(); ++c) {
                    maxRows = std::max(maxRows, static_cast<int>(cols[c].size()));
                    for (std::size_t r = 0; r < cols[c].size(); ++r)
                        posMap[cols[c][r]] = ImVec2(30.0f + static_cast<float>(c) * kStepX, 24.0f + static_cast<float>(r) * kStepY);
                }
                const float graphW = std::max(640.0f, static_cast<float>(cols.size()) * kStepX + 80.0f);
                const float graphH = std::max(240.0f, maxRows * kStepY + 60.0f);
                static std::string s_techGraphSelected;
                static ImVec2 s_techPan{0.0f, 0.0f};
                ImGui::TextDisabled("拖拽空白处平移视图；点击节点在下方编辑前置需求（蓝框=建筑/单位，紫框=升级，红框=缺失依赖或成环）。");
                ImGui::BeginChild("##techDepGraphScroll", ImVec2(0, std::min(300.0f, graphH + 16.0f)), true,
                                  ImGuiWindowFlags_AlwaysHorizontalScrollbar | ImGuiWindowFlags_AlwaysVerticalScrollbar);
                ImGui::InvisibleButton("##techGraphCanvas", ImVec2(graphW, graphH), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
                const ImVec2 origin = ImGui::GetItemRectMin();
                ImDrawList* dl = ImGui::GetWindowDrawList();
                dl->AddRectFilled(origin, ImVec2(origin.x + graphW, origin.y + graphH), IM_COL32(20, 23, 32, 255));
                if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                    ImGui::SetScrollX(ImGui::GetScrollX() - ImGui::GetIO().MouseDelta.x);
                    ImGui::SetScrollY(ImGui::GetScrollY() - ImGui::GetIO().MouseDelta.y);
                }
                auto nodeScreen = [&](const std::string& id) {
                    const ImVec2 p = posMap[id];
                    return ImVec2(origin.x + p.x, origin.y + p.y);
                };
                auto drawDepArrow = [&](ImVec2 a, ImVec2 b, ImU32 col) {
                    dl->AddLine(a, b, col, 1.6f);
                    ImVec2 dir(b.x - a.x, b.y - a.y);
                    const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
                    if (len > 1.0f) {
                        dir.x /= len; dir.y /= len;
                        const ImVec2 p1(b.x - dir.x * 9.0f - dir.y * 4.0f, b.y - dir.y * 9.0f + dir.x * 4.0f);
                        const ImVec2 p2(b.x - dir.x * 9.0f + dir.y * 4.0f, b.y - dir.y * 9.0f - dir.x * 4.0f);
                        dl->AddTriangleFilled(b, p1, p2, col);
                    }
                };
                for (const auto& id : nodeIds) {
                    const ImVec2 p0 = nodeScreen(id);
                    for (const auto& d : deps[id]) {
                        if (!inGraph.count(d.first)) continue;
                        const ImVec2 q0 = nodeScreen(d.first);
                        drawDepArrow(ImVec2(q0.x + kTW, q0.y + kTH * 0.5f), ImVec2(p0.x, p0.y + kTH * 0.5f), IM_COL32(115, 165, 225, 190));
                    }
                }
                for (const auto& id : nodeIds) {
                    const ImVec2 p0 = nodeScreen(id);
                    const ImVec2 p1(p0.x + kTW, p0.y + kTH);
                    ImU32 border = isUpgradeMap[id] ? IM_COL32(185, 120, 245, 255) : IM_COL32(95, 175, 245, 255);
                    if (hasMissingOrCycle[id]) border = IM_COL32(245, 85, 85, 255);
                    if (id == s_techGraphSelected) {
                        dl->AddRect(ImVec2(p0.x - 2, p0.y - 2), ImVec2(p1.x + 2, p1.y + 2), IM_COL32(255, 220, 80, 255), 4.0f, 0, 2.5f);
                    }
                    dl->AddRectFilled(p0, p1, IM_COL32(38, 44, 62, 255), 4.0f);
                    dl->AddRect(p0, p1, border, 4.0f, 0, 1.5f);
                    std::string lbl = id.size() > 30 ? id.substr(id.size() - 30) : id;
                    dl->AddText(ImVec2(p0.x + 6, p0.y + 4), IM_COL32(235, 238, 248, 255), lbl.c_str());
                    dl->AddText(ImVec2(p0.x + 6, p0.y + 23), IM_COL32(175, 185, 205, 255),
                                std::format("{} 项前置依赖", deps[id].size()).c_str());
                    if (ImGui::IsItemHovered() && ImGui::IsMouseHoveringRect(p0, p1)) {
                        ImGui::SetTooltip("%s\n点击编辑前置科技/建筑", protoDisplayName(id).c_str());
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) s_techGraphSelected = id;
                    }
                }
                ImGui::EndChild();

                if (!s_techGraphSelected.empty()) {
                    const std::string oid = s_techGraphSelected;
                    ImGui::Separator();
                    ImGui::TextColored(ImVec4(0.5f, 0.86f, 1.0f, 1.0f), "选中节点: %s", protoDisplayName(oid).c_str());
                    for (int fieldKind = 0; fieldKind < 2; ++fieldKind) {
                        const char* fk = (fieldKind == 0) ? "requires_buildings" : "requires_upgrades";
                        const FieldValue fv = st.project.objectDb.resolveField(oid, fk);
                        std::vector<std::string> items = splitCsv(std::get_if<std::string>(&fv) ? *std::get_if<std::string>(&fv) : std::string());
                        ImGui::Text("%s (%zu)", fk, items.size());
                        ImGui::SameLine();
                        if (ImGui::SmallButton(fieldKind == 0 ? "+ 添加前置建筑##tb" : "+ 添加前置升级##tu")) {
                            std::vector<std::string> next = items;
                            next.push_back(fieldKind == 0 ? "unit.base.barracks" : "upgrade.base.attack");
                            commitObjectCsv(oid, fk, joinCsv(next), "添加前置科技需求");
                        }
                        for (int ri = 0; ri < static_cast<int>(items.size()); ++ri) {
                            ImGui::PushID((std::string(fk) + "_" + std::to_string(ri)).c_str());
                            std::string raw = items[static_cast<std::size_t>(ri)];
                            std::string baseId = raw;
                            std::string suffix;
                            const auto sep = raw.find_first_of(":@");
                            if (sep != std::string::npos) { baseId = raw.substr(0, sep); suffix = raw.substr(sep); }
                            std::vector<std::string> cands = fieldKind == 0 ? UnitProtoCandidates(st) : std::vector<std::string>{};
                            if (fieldKind == 1) for (const auto* r : st.project.objectDb.listByKind("upgrade")) cands.push_back(r->id);
                            ImGui::SetNextItemWidth(300);
                            std::string editId = baseId;
                            if (DrawRefCombo(st, "##reqproto", editId, cands, 300.0f, "(选择原型)") && !editId.empty()) {
                                auto next = items;
                                next[static_cast<std::size_t>(ri)] = editId + suffix;
                                commitObjectCsv(oid, fk, joinCsv(next), "修改前置科技需求");
                            }
                            if (fieldKind == 1) {
                                ImGui::SameLine();
                                int lvl = 1;
                                if (!suffix.empty()) {
                                    try { lvl = std::max(1, std::stoi(suffix.substr(1))); } catch (...) { lvl = 1; }
                                }
                                ImGui::SetNextItemWidth(90);
                                if (ImGui::InputInt("等级", &lvl)) {
                                    lvl = std::max(1, lvl);
                                    auto next = items;
                                    next[static_cast<std::size_t>(ri)] = baseId + (lvl > 1 ? (":" + std::to_string(lvl)) : std::string());
                                    commitObjectCsv(oid, fk, joinCsv(next), "修改前置科技等级");
                                }
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("删除##reqdel")) {
                                auto next = items;
                                next.erase(next.begin() + ri);
                                commitObjectCsv(oid, fk, joinCsv(next), "删除前置科技需求");
                            }
                            ImGui::PopID();
                        }
                    }
                }
            }

            ImGui::Separator();
            if (ImGui::CollapsingHeader("按玩家槽位科技可用性矩阵 (Scenario Techtree Availability)", ImGuiTreeNodeFlags_DefaultOpen)) {
                auto slots = st.project.effectivePlayerSlots();
                if (slots.empty()) for (int i = 1; i <= 8; ++i) { PlayerSlotDef s; s.id = i; s.name = "玩家" + std::to_string(i); slots.push_back(s); }
                static int s_availPlayerId = 1;
                bool foundPlayer = false;
                for (const auto& s : slots) if (s.id == s_availPlayerId) foundPlayer = true;
                if (!foundPlayer) s_availPlayerId = slots.front().id;
                ImGui::SetNextItemWidth(240);
                std::string selSlotLabel = std::format("玩家 {}", s_availPlayerId);
                for (const auto& s : slots) if (s.id == s_availPlayerId) selSlotLabel = std::format("玩家 {} ({})", s.id, s.name);
                if (ImGui::BeginCombo("玩家槽位##techAvailPlayer", selSlotLabel.c_str())) {
                    for (const auto& s : slots) {
                        const std::string lbl = std::format("玩家 {} - {}", s.id, s.name);
                        if (ImGui::Selectable(lbl.c_str(), s.id == s_availPlayerId)) s_availPlayerId = s.id;
                    }
                    ImGui::EndCombo();
                }
                // Cleaner label preview using matched slot name.
                auto pushTechMapEdit = [&](const std::string& label,
                                          const std::map<int32_t, std::vector<std::string>>& before,
                                          const std::map<int32_t, std::vector<std::string>>& after) {
                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                        label,
                        [&st, after]() { st.project.techAvailabilityDisabled = after; st.projectDirty = true; },
                        [&st, before]() { st.project.techAvailabilityDisabled = before; st.projectDirty = true; }));
                };
                auto isProtoDisabled = [&](const std::string& pid) {
                    auto it = st.project.techAvailabilityDisabled.find(s_availPlayerId);
                    if (it == st.project.techAvailabilityDisabled.end()) return false;
                    return std::find(it->second.begin(), it->second.end(), pid) != it->second.end();
                };
                ImGui::SameLine();
                if (ImGui::SmallButton("全部启用（清空该玩家禁用）")) {
                    const auto before = st.project.techAvailabilityDisabled;
                    auto after = before;
                    after[s_availPlayerId].clear();
                    pushTechMapEdit("清空玩家科技禁用", before, after);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("复制当前玩家配置到所有玩家")) {
                    const auto before = st.project.techAvailabilityDisabled;
                    auto after = before;
                    const std::vector<std::string> list = after.count(s_availPlayerId) ? after[s_availPlayerId] : std::vector<std::string>{};
                    for (const auto& s : slots) after[s.id] = list;
                    pushTechMapEdit("同步科技可用性到所有玩家", before, after);
                }

                static int s_availKindFilter = 0;
                ImGui::RadioButton("全部##tf0", &s_availKindFilter, 0); ImGui::SameLine();
                ImGui::RadioButton("单位 (unit)##tf1", &s_availKindFilter, 1); ImGui::SameLine();
                ImGui::RadioButton("升级 (upgrade)##tf2", &s_availKindFilter, 2);
                static std::string s_availSearch;
                ImGui::SetNextItemWidth(260);
                EditorInputStdString("搜索原型 ID 或名称##techAvailSearch", s_availSearch);
                ImGui::TextDisabled("勾选 = 允许该玩家训练/建造/研发；取消勾选即对该玩家禁用（AI 与 SimCore 均强制拦截）。");

                ImGui::BeginChild("##techAvailList", ImVec2(0, 340.0f), true);
                for (const char* kind : {"unit", "upgrade"}) {
                    if ((s_availKindFilter == 1 && std::string(kind) != "unit") ||
                        (s_availKindFilter == 2 && std::string(kind) != "upgrade")) continue;
                    ImGui::Separator();
                    ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "%s 原型", kind);
                    for (const auto* rec : st.project.objectDb.listByKind(kind)) {
                        const std::string disp = protoDisplayName(rec->id);
                        if (!s_availSearch.empty() && !ContainsCaseInsensitive(disp, s_availSearch) &&
                            !ContainsCaseInsensitive(rec->id, s_availSearch)) continue;
                        ImGui::PushID(rec->id.c_str());
                        bool allowed = !isProtoDisabled(rec->id);
                        if (ImGui::Checkbox(std::format("允许该玩家训练/研发 — {}##allow", disp).c_str(), &allowed)) {
                            const auto before = st.project.techAvailabilityDisabled;
                            auto after = before;
                            auto& vec = after[s_availPlayerId];
                            vec.erase(std::remove(vec.begin(), vec.end(), rec->id), vec.end());
                            if (!allowed) vec.push_back(rec->id);
                            pushTechMapEdit(allowed ? "启用玩家科技" : "禁用玩家科技", before, after);
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndChild();
            }
            ImGui::EndTabItem();
        }

        // 7. Random Dungeon & Balance
        if (ImGui::BeginTabItem("随机副本与平衡参数", nullptr, storyTabFlags(7))) {
            GameBalanceConfig& cfg = st.project.balance;
            ImGui::TextColored({1.0f, 0.78f, 0.28f, 1.0f}, "随机副本生成器 (%d大魔兽主题 + 词缀 + 确定性种子)", kDungeonThemeCount);
            static const char* kThemes[] = {
                "血色修道院", "熔火之心", "冰冠堡垒", "斯坦索姆", "黑暗神殿",
                "纳克萨玛斯", "太阳之井高地", "海加尔山之战", "黑翼之巢",
                "奥妮克希亚的巢穴", "安其拉神殿", "风暴要塞", "毒蛇神殿",
            };
            static_assert(std::size(kThemes) == kDungeonThemeCount, "kThemes must match kDungeonThemeCount");
            static const char* kDiffs[]  = {"普通 (1.0x)", "英雄 (1.45x)", "史诗 (2.0x)", "大秘境 Mythic+ (指数缩放)"};
            st.dungThemeIdx = std::clamp(st.dungThemeIdx, 0, kDungeonThemeCount - 1);
            ImGui::Combo("副本主题", &st.dungThemeIdx, kThemes, kDungeonThemeCount);
            ImGui::SliderInt("副本等级 (秘境层数)", &st.dungLevel, 1, kMaxDungeonLevel);
            ImGui::Combo("副本难度", &st.dungDiffIdx, kDiffs, 4);
            ImGui::TextDisabled("等级门槛：Lv.1-39 仅普通 · Lv.40 解锁英雄 · Lv.60 解锁史诗/大秘境 | 掉落 T0/T1/T2+（野外最高 T0，掉率每级 -1%）");
            ImGui::InputInt("随机种子", &st.dungSeed);
            ImGui::SameLine();
            if (ImGui::SmallButton("换种子")) st.dungSeed = (st.dungSeed * 1664525 + 1013904223) & 0x7FFFFFFF;

            ImGui::Text("大秘境词缀 (9 选，仅普通/英雄/史诗手动生效；大秘境难度按钥石层数+种子自动轮换):");
            bool afFort = (st.dungAffixes & Affix_Fortified) != 0;
            bool afTyr  = (st.dungAffixes & Affix_Tyrannical) != 0;
            bool afRag  = (st.dungAffixes & Affix_Raging) != 0;
            bool afBol  = (st.dungAffixes & Affix_Bolstering) != 0;
            bool afVol  = (st.dungAffixes & Affix_Volcanic) != 0;
            bool afBur  = (st.dungAffixes & Affix_Bursting) != 0;
            bool afSan  = (st.dungAffixes & Affix_Sanguine) != 0;
            bool afQua  = (st.dungAffixes & Affix_Quaking) != 0;
            bool afGri  = (st.dungAffixes & Affix_Grievous) != 0;
            if (ImGui::Checkbox("强韧(小怪+血/伤)", &afFort)) { if (afFort) st.dungAffixes |= Affix_Fortified; else st.dungAffixes &= ~Affix_Fortified; }
            ImGui::SameLine();
            if (ImGui::Checkbox("残暴(Boss+血/伤)", &afTyr)) { if (afTyr) st.dungAffixes |= Affix_Tyrannical; else st.dungAffixes &= ~Affix_Tyrannical; }
            if (ImGui::Checkbox("暴怒(<30%血+45%伤)", &afRag)) { if (afRag) st.dungAffixes |= Affix_Raging; else st.dungAffixes &= ~Affix_Raging; }
            ImGui::SameLine();
            if (ImGui::Checkbox("激励(死亡强化友军)", &afBol)) { if (afBol) st.dungAffixes |= Affix_Bolstering; else st.dungAffixes &= ~Affix_Bolstering; }
            ImGui::SameLine();
            if (ImGui::Checkbox("火山(脚下喷火)", &afVol)) { if (afVol) st.dungAffixes |= Affix_Volcanic; else st.dungAffixes &= ~Affix_Volcanic; }
            if (ImGui::Checkbox("崩裂(阵亡全队掉血)", &afBur)) { if (afBur) st.dungAffixes |= Affix_Bursting; else st.dungAffixes &= ~Affix_Bursting; }
            ImGui::SameLine();
            if (ImGui::Checkbox("血池(阵亡留血池)", &afSan)) { if (afSan) st.dungAffixes |= Affix_Sanguine; else st.dungAffixes &= ~Affix_Sanguine; }
            ImGui::SameLine();
            if (ImGui::Checkbox("震地(周期脚下地震)", &afQua)) { if (afQua) st.dungAffixes |= Affix_Quaking; else st.dungAffixes &= ~Affix_Quaking; }
            ImGui::SameLine();
            if (ImGui::Checkbox("重伤(残血流血)", &afGri)) { if (afGri) st.dungAffixes |= Affix_Grievous; else st.dungAffixes &= ~Affix_Grievous; }
            if (st.dungDiffIdx == 3) {
                const int32_t keyLv = std::clamp(st.dungLevel, kMinKeystoneLevel, kMaxKeystoneLevel);
                const uint32_t rolled = RollDungeonAffixesForLevel(keyLv, static_cast<uint64_t>(std::max(1, st.dungSeed)));
                ImGui::TextColored({0.86f, 0.66f, 1.0f, 1.0f}, "大秘境自动词缀 (钥石 +%d): %s",
                                   keyLv, DungeonAffixNamesZh(rolled).c_str());
            }

            auto mobSc  = DungeonGenerator::ComputeMonsterScaling(cfg, st.dungLevel, static_cast<DungeonDifficulty>(st.dungDiffIdx), st.dungAffixes, false, 1);
            auto bossSc = DungeonGenerator::ComputeMonsterScaling(cfg, st.dungLevel, static_cast<DungeonDifficulty>(st.dungDiffIdx), st.dungAffixes, true, 1);
            ImGui::TextColored({0.55f, 0.90f, 1.0f, 1.0f}, "实时缩放 -> 小怪: 血x%.2f 伤x%.2f 护甲+%.1f | Boss: 血x%.2f 伤x%.2f",
                               mobSc.hpMult, mobSc.dmgMult, mobSc.bonusArmor, bossSc.hpMult, bossSc.dmgMult);

            if (ImGui::Button("生成并进入随机副本 (PIE)", ImVec2(-1, 28))) {
                if (!st.pieRunning) st.startPie();
                if (st.pieRunning && st.pieSim) {
                    st.pieSim->balanceConfig() = cfg;
                    SimCommand cmd;
                    cmd.tick = st.pieSim->currentTick();
                    cmd.kind = SimCommandKind::EnterDungeon;
                    cmd.slotIndex = st.dungThemeIdx;
                    cmd.level = st.dungLevel;
                    cmd.targetPos = {static_cast<float>(st.dungDiffIdx), static_cast<float>(st.dungAffixes)};
                    cmd.protoOrAbilityId = std::to_string(static_cast<uint64_t>(std::max(1, st.dungSeed)));
                    st.pieSim->enqueueCommand(std::move(cmd));
                    st.statusBanner = std::format("已生成随机副本: {} Lv.{}", kThemes[st.dungThemeIdx], st.dungLevel);
                }
            }
            if (ImGui::CollapsingHeader("游戏平衡参数调优 (GameBalanceConfig)")) {
                static ImGuiID balanceEditItem = 0;
                static GameBalanceConfig balanceEditBefore;
                const GameBalanceConfig balanceFrameBefore = cfg;
                auto commitBalance = [&](const GameBalanceConfig& before, const GameBalanceConfig& after) {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "调整游戏平衡参数",
                        [&st, after]() {
                            st.project.balance = after;
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) st.pieSim->balanceConfig() = after;
                        },
                        [&st, before]() {
                            st.project.balance = before;
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) st.pieSim->balanceConfig() = before;
                        }));
                    st.projectDirty = true;
                };
                auto trackBalance = [&]() {
                    if (ImGui::IsItemEdited()) {
                        st.projectDirty = true;
                        if (st.pieRunning && st.pieSim) st.pieSim->balanceConfig() = cfg;
                    }
                    TrackImGuiWidgetEdit(balanceEditItem, balanceEditBefore, balanceFrameBefore, cfg, commitBalance);
                };
                ImGui::SliderFloat("每级血量成长", &cfg.hpScalePerLevel, 0.05f, 1.0f, "+%.0f%%"); trackBalance();
                ImGui::SliderFloat("每级血量复利成长", &cfg.hpScaleQuadratic, 0.0f, 0.10f, "+%.3f/级^2"); trackBalance();
                ImGui::SliderFloat("每级伤害成长", &cfg.dmgScalePerLevel, 0.05f, 1.0f, "+%.0f%%"); trackBalance();
                ImGui::SliderFloat("每级额外护甲", &cfg.armorScalePerLevel, 0.0f, 72.0f, "+%.1f"); trackBalance();
                ImGui::SliderFloat("每级奖励成长", &cfg.expScalePerLevel, 0.05f, 1.0f, "+%.0f%%"); trackBalance();
                ImGui::SliderFloat("每级金币成长", &cfg.goldScalePerLevel, 0.05f, 1.0f, "+%.0f%%"); trackBalance();
                ImGui::SliderFloat("组队每人血量加成", &cfg.partySizeHpBonus, 0.0f, 1.0f, "+%.0f%%"); trackBalance();
                ImGui::SliderFloat("组队每人伤害加成", &cfg.partySizeDmgBonus, 0.0f, 1.0f, "+%.0f%%"); trackBalance();
                ImGui::SliderFloat("英雄难度倍率", &cfg.heroicMultiplier, 1.0f, 3.0f, "%.2fx"); trackBalance();
                ImGui::SliderFloat("史诗难度倍率", &cfg.mythicMultiplier, 1.0f, 5.0f, "%.2fx"); trackBalance();
                ImGui::SliderFloat("大秘境层数指数底", &cfg.mythicPlusExpBase, 1.02f, 1.35f, "%.3f"); trackBalance();
                ImGui::SliderFloat("全局玩家伤害", &cfg.globalPlayerDmgMult, 0.25f, 4.0f, "%.2fx"); trackBalance();
                ImGui::SliderFloat("全局怪物伤害", &cfg.globalMonsterDmgMult, 0.25f, 4.0f, "%.2fx"); trackBalance();
            }

            // 6b. Per-theme dungeon definitions (data-driven: authored here, saved to extras.json).
            if (ImGui::CollapsingHeader("副本主题定义 (13 主题，可编辑并随地图保存)")) {
                if (st.project.dungeonThemes.empty()) {
                    st.project.dungeonThemes.resize(static_cast<std::size_t>(kDungeonThemeCount));
                    for (int i = 0; i < kDungeonThemeCount; ++i) {
                        st.project.dungeonThemes[static_cast<std::size_t>(i)] =
                            DefaultDungeonThemeDef(static_cast<DungeonTheme>(i));
                    }
                }
                if (static_cast<int>(st.project.dungeonThemes.size()) < kDungeonThemeCount) {
                    st.project.dungeonThemes.resize(static_cast<std::size_t>(kDungeonThemeCount));
                    for (int i = 0; i < kDungeonThemeCount; ++i) {
                        if (st.project.dungeonThemes[static_cast<std::size_t>(i)].nameZh.empty()) {
                            st.project.dungeonThemes[static_cast<std::size_t>(i)] =
                                DefaultDungeonThemeDef(static_cast<DungeonTheme>(i));
                        }
                    }
                }
                const int themeIdx = std::clamp(st.dungThemeIdx, 0, kDungeonThemeCount - 1);
                DungeonThemeDef& d = st.project.dungeonThemes[static_cast<std::size_t>(themeIdx)];
                auto markDirty = [&]() { st.projectDirty = true; };
                const std::vector<DungeonThemeDef> themeFrameBefore = st.project.dungeonThemes;
                static ImGuiID themeEditItem = 0;
                static std::vector<DungeonThemeDef> themeEditBefore;
                auto commitThemeEdit = [&](const std::vector<DungeonThemeDef>& before, const std::vector<DungeonThemeDef>& after) {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "修改副本主题定义",
                        [&st, after]() { st.project.dungeonThemes = after; st.projectDirty = true; },
                        [&st, before]() { st.project.dungeonThemes = before; st.projectDirty = true; }));
                    st.projectDirty = true;
                };
                auto trackTheme = [&]() {
                    TrackImGuiWidgetEdit(themeEditItem, themeEditBefore, themeFrameBefore, st.project.dungeonThemes, commitThemeEdit);
                };
                auto flushThemePending = [&]() {
                    if (themeEditItem != 0) {
                        commitThemeEdit(themeEditBefore, st.project.dungeonThemes);
                        themeEditItem = 0;
                    }
                };

                ImGui::TextColored({1.0f, 0.82f, 0.35f, 1.0f}, "正在编辑主题 [%d] %s", themeIdx, d.nameZh.c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("恢复该主题默认值##dungrestore")) {
                    flushThemePending();
                    auto beforeRestore = st.project.dungeonThemes;
                    d = DefaultDungeonThemeDef(static_cast<DungeonTheme>(themeIdx));
                    markDirty();
                    auto afterRestore = st.project.dungeonThemes;
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "恢复副本主题默认值",
                        [&st, afterRestore]() { st.project.dungeonThemes = afterRestore; st.projectDirty = true; },
                        [&st, beforeRestore]() { st.project.dungeonThemes = beforeRestore; st.projectDirty = true; }));
                }

                if (EditorInputStdString("主题名称", d.nameZh)) { markDirty(); } trackTheme();
                if (EditorInputStdString("关底 Boss 原型", d.bossProto)) { markDirty(); } trackTheme();
                if (EditorInputStdString("主装饰物类型", d.doodadKind)) { markDirty(); } trackTheme();

                if (ImGui::InputInt("房间数量", &d.roomCount, 1, 2)) { d.roomCount = std::clamp(d.roomCount, 3, 14); markDirty(); } trackTheme();
                if (ImGui::InputInt("战斗房怪物数", &d.mobsPerCombatRoom, 1, 2)) { d.mobsPerCombatRoom = std::clamp(d.mobsPerCombatRoom, 1, 12); markDirty(); } trackTheme();
                if (ImGui::InputInt("精英房数量", &d.eliteRooms, 1, 1)) { d.eliteRooms = std::clamp(d.eliteRooms, 0, 8); markDirty(); } trackTheme();
                if (ImGui::InputInt("宝箱房数量", &d.treasureRooms, 1, 1)) { d.treasureRooms = std::clamp(d.treasureRooms, 0, 8); markDirty(); } trackTheme();
                if (ImGui::InputInt("陷阱数量", &d.trapsCount, 1, 1)) { d.trapsCount = std::clamp(d.trapsCount, 0, 12); markDirty(); } trackTheme();
                if (ImGui::InputInt("每房装饰物数", &d.doodadsPerRoom, 1, 2)) { d.doodadsPerRoom = std::clamp(d.doodadsPerRoom, 0, 24); markDirty(); } trackTheme();
                if (ImGui::InputInt("Boss 护卫数", &d.bossGuards, 1, 1)) { d.bossGuards = std::clamp(d.bossGuards, 0, 8); markDirty(); } trackTheme();
                if (ImGui::Checkbox("浅水池", &d.shallowPools)) markDirty(); trackTheme();
                if (ImGui::Checkbox("Boss 使用专属掉落表", &d.useSignatureBossLoot)) markDirty(); trackTheme();

                auto csvRow = [&](const char* label, std::vector<std::string>& list) {
                    std::string joined;
                    for (std::size_t i = 0; i < list.size(); ++i) {
                        if (i) joined += ',';
                        joined += list[i];
                    }
                    char buf[512]{};
                    std::strncpy(buf, joined.c_str(), sizeof(buf) - 1);
                    if (ImGui::InputText(label, buf, sizeof(buf))) {
                        list.clear();
                        std::string_view sv(buf);
                        std::size_t pos = 0;
                        while (pos < sv.size()) {
                            auto comma = sv.find(',', pos);
                            std::string_view tok = sv.substr(pos, comma == std::string_view::npos ? std::string_view::npos : comma - pos);
                            while (!tok.empty() && tok.front() == ' ') tok.remove_prefix(1);
                            while (!tok.empty() && tok.back() == ' ') tok.remove_suffix(1);
                            if (!tok.empty()) list.emplace_back(tok);
                            if (comma == std::string_view::npos) break;
                            pos = comma + 1;
                        }
                        markDirty();
                    }
                    trackTheme();
                };
                csvRow("小怪池 (CSV)", d.trashPool);
                csvRow("精英池 (CSV)", d.elitePool);
                csvRow("墙面装饰 (CSV)", d.wallKinds);
                csvRow("室内装饰 (CSV)", d.interiorKinds);
                csvRow("地标建筑 (CSV)", d.buildingKinds);
                csvRow("可破坏物池 (CSV)", d.destructibleProtos);

                static const char* kTilesetLabels[] = {"洛丹伦", "灰谷", "诺森德", "外域", "自定义"};
                if (ImGui::Combo("地形材质集", &d.tileset, kTilesetLabels, 5)) markDirty(); trackTheme();
                static const char* kCliffLabels[] = {"岩石", "寒冰", "火山", "砂岩"};
                if (ImGui::Combo("悬崖材质", &d.cliffType, kCliffLabels, 4)) markDirty(); trackTheme();
                static const char* kWeatherLabels[] = {"晴朗", "降雨", "降雪", "浓雾"};
                if (ImGui::Combo("副本天气", &d.weather, kWeatherLabels, 4)) markDirty(); trackTheme();
                if (ImGui::SliderFloat("副本起始时间", &d.startHour, 0.0f, 24.0f, "%.1f h")) markDirty(); trackTheme();
                if (ImGui::Checkbox("启用副本水面", &d.enableWater)) markDirty(); trackTheme();
                if (d.enableWater) { if (ImGui::SliderFloat("水面高度", &d.waterLevel, -1.0f, 0.5f, "%.2f")) markDirty(); trackTheme(); }
                if (ImGui::ColorEdit3("水面颜色##dwater", &d.waterColor.r)) markDirty(); trackTheme();
                if (ImGui::ColorEdit3("天空顶色##dsky", &d.skyTopColor.r)) markDirty(); trackTheme();
                if (ImGui::ColorEdit3("雾效颜色##dfog", &d.fogColor.r)) markDirty(); trackTheme();
                if (ImGui::TreeNode("地表混合权重 (8通道 Splat, 0-255)")) {
                    auto splatRow = [&](const char* label, std::array<uint8_t, 8>& sp) {
                        ImGui::PushID(label);
                        ImGui::Text("%s", label);
                        int a[4] = {sp[0], sp[1], sp[2], sp[3]};
                        int b[4] = {sp[4], sp[5], sp[6], sp[7]};
                        if (ImGui::DragInt4("草/泥/岩/雪", a, 2.0f, 0, 255)) {
                            for (int i = 0; i < 4; ++i) sp[static_cast<std::size_t>(i)] = static_cast<uint8_t>(std::clamp(a[i], 0, 255));
                            markDirty();
                        } trackTheme();
                        if (ImGui::DragInt4("秋/苔/焦/冰", b, 2.0f, 0, 255)) {
                            for (int i = 0; i < 4; ++i) sp[static_cast<std::size_t>(i + 4)] = static_cast<uint8_t>(std::clamp(b[i], 0, 255));
                            markDirty();
                        } trackTheme();
                        ImGui::PopID();
                    };
                    splatRow("墙体地表 (wallSplat)", d.wallSplat);
                    splatRow("主地面 (floorSplat)", d.floorSplat);
                    splatRow("副地面 (altFloorSplat)", d.altFloorSplat);
                    ImGui::TreePop();
                }

                if (ImGui::SmallButton("全部主题恢复默认##dungrestoreall")) {
                    flushThemePending();
                    auto beforeClear = st.project.dungeonThemes;
                    st.project.dungeonThemes.clear();
                    markDirty();
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "全部副本主题恢复默认",
                        [&st]() { st.project.dungeonThemes.clear(); st.projectDirty = true; },
                        [&st, beforeClear]() { st.project.dungeonThemes = beforeClear; st.projectDirty = true; }));
                }
            }
            ImGui::EndTabItem();
        }

        // 8. PvP Balance & Custom Arena Visual Editor
        if (ImGui::BeginTabItem("PvP 与竞技场配置", nullptr, storyTabFlags(8))) {
            PvpBalanceConfig& pb = st.project.pvpBalance;
            PvpCustomArenaConfig& pa = st.project.pvpCustomArena;

            auto syncPvpToPie = [&]() {
                if (st.pieRunning && st.pieSim) {
                    st.pieSim->pvpBalanceConfig() = st.project.pvpBalance;
                    st.pieSim->setCustomPvpArenaConfig(st.project.pvpCustomArena);
                    st.pieSim->setPvpRewardConfig(st.project.pvpRewards);
                }
            };

            ImGui::TextColored({1.0f, 0.72f, 0.32f, 1.0f}, "PvP 竞技场编辑器与规则调优（随地图工程与 .wmap 持久化保存）");

            // ---- 8a. Quick PIE Launch & Built-in Arena Template Import ----
            static const char* kPvpModes[] = {"1v1 单挑赛", "2v2 双人赛", "3v3 战队赛"};
            static constexpr PvpMode kPvpModeEnums[3] = {PvpMode::Arena1v1, PvpMode::Arena2v2, PvpMode::Arena3v3};
            static const char* kPvpArenas[] = {
                "内置 · 试炼竞技场（四柱对称）",
                "内置 · 双桥高台竞技场",
                "内置 · 裂隙祭坛遗迹",
                "当前地图 · 自定义竞技场"
            };
            st.pvpPreviewModeIdx = std::clamp(st.pvpPreviewModeIdx, 0, 2);
            st.pvpPreviewArenaIdx = std::clamp(st.pvpPreviewArenaIdx, 0, 3);

            ImGui::SetNextItemWidth(160.0f);
            ImGui::Combo("试玩模式##pvpMode", &st.pvpPreviewModeIdx, kPvpModes, 3);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(230.0f);
            ImGui::Combo("试玩场地##pvpArena", &st.pvpPreviewArenaIdx, kPvpArenas, 4);
            ImGui::Checkbox("试玩启用公平属性模板 (Lv.60 + 86装等)##pvpNorm", &st.pvpPreviewNormalizeGear);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(120.0f);
            ImGui::InputInt("种子##pvpSeed", &st.pvpPreviewSeed);
            ImGui::SameLine();
            if (ImGui::SmallButton("换种子##pvpSeedRnd")) {
                st.pvpPreviewSeed = (st.pvpPreviewSeed * 1664525 + 1013904223) & 0x7FFFFFFF;
            }

            const bool customSelectedButOff = (st.pvpPreviewArenaIdx == 3 && !pa.enabled);
            if (customSelectedButOff) {
                ImGui::TextColored({1.0f, 0.56f, 0.36f, 1.0f}, "提示：尚未勾选下方“启用当前地图作为自定义 PvP 竞技场”，试玩时将自动启用或可先勾选配置。");
            }
            if (ImGui::Button("⚔ 进入 PvP 竞技场试玩 (PIE)##pvpPieLaunch", ImVec2(-1, 28))) {
                if (customSelectedButOff) {
                    pa.enabled = true;
                    st.projectDirty = true;
                }
                if (!st.pieRunning) st.startPie();
                if (st.pieRunning && st.pieSim) {
                    syncPvpToPie();
                    SimCommand cmd;
                    cmd.tick = st.pieSim->currentTick();
                    cmd.player = 1;
                    cmd.kind = SimCommandKind::StartPvpMatch;
                    const auto mapEnum = static_cast<PvpArenaMap>(st.pvpPreviewArenaIdx);
                    cmd.slotIndex = (static_cast<int32_t>(kPvpModeEnums[st.pvpPreviewModeIdx]) << 8) | static_cast<int32_t>(mapEnum);
                    cmd.level = st.pvpPreviewNormalizeGear ? 1 : 0;
                    cmd.protoOrAbilityId = std::to_string(static_cast<uint64_t>(std::max(1, st.pvpPreviewSeed)));
                    st.pieSim->enqueueCommand(std::move(cmd));
                    st.statusBanner = std::format("已进入 PvP 竞技场试玩：{} ({})", kPvpArenas[st.pvpPreviewArenaIdx], kPvpModes[st.pvpPreviewModeIdx]);
                }
            }

            // PIE live PvP reward & honor debug strip
            if (st.pieRunning && st.pieSim) {
                const auto& prof = st.pieSim->pvpProfile(1);
                ImGui::Spacing();
                ImGui::TextColored({1.0f, 0.86f, 0.42f, 1.0f},
                    "PIE 试玩调试（玩家1）：荣誉 %d · 评分 %d (最高 %d) · 竞技场胜场 %d · 决斗胜场 %d",
                    prof.honorPoints, prof.arenaRating, prof.peakArenaRating, prof.arenaWins, prof.duelWins);
                if (ImGui::SmallButton("+500 荣誉##pieHonor500")) { st.pieSim->addPvpHonor(1, 500); }
                ImGui::SameLine();
                if (ImGui::SmallButton("+2000 荣誉##pieHonor2000")) { st.pieSim->addPvpHonor(1, 2000); }
                ImGui::SameLine();
                if (ImGui::SmallButton("评分设为 1750##pieRat1750")) { st.pieSim->setPvpRating(1, 1750); }
                ImGui::SameLine();
                if (ImGui::SmallButton("胜场 +3##pieWins3")) { st.pieSim->addPvpWins(1, 3); }
                ImGui::SameLine();
                if (ImGui::SmallButton("重置战绩##piePvpReset")) { st.pieSim->resetPvpProfile(1); }
                ImGui::SameLine();
                if (ImGui::SmallButton("🏆 打开 PvP 奖励大厅##pieOpenPvpRew")) {
                    st.pieShowPvp = true;
                    st.piePvpState.activeTab = 1;
                }
            }

            ImGui::Spacing();
            ImGui::TextColored({0.58f, 0.90f, 1.0f, 1.0f}, "从内置对称竞技场一键导入到当前画布（导入后可自由雕刻地形、移动石柱/大门/出生点，支持 Ctrl+Z 撤销）：");
            auto requestImportArenaTemplate = [&](PvpArenaMap tplMap) {
                const char* tplName = PvpArenaGenerator::ArenaMapNameZh(tplMap);
                st.requestConfirm(
                    std::string("导入竞技场模板：") + tplName,
                    "将用所选 56x44 对称竞技场模板覆盖当前地形、交互物及自定义 PvP 点位（支持 Ctrl+Z 撤销），确认继续？",
                    [&st, tplMap, tplName]() {
                        struct ArenaImportSnap {
                            TerrainMap terrain;
                            std::vector<InteractableDef> interactables;
                            std::vector<PlayerSlotDef> playerSlots;
                            Rect playableRect{};
                            Rect cameraBounds{};
                            int32_t weather = 0;
                            float timeOfDay = 14.0f;
                            PvpCustomArenaConfig customArena;
                        };
                        ArenaImportSnap before{
                            st.project.terrain,
                            st.project.interactables,
                            st.project.playerSlots,
                            st.project.playableRect,
                            st.project.cameraBounds,
                            st.project.initialWeather,
                            st.project.initialTimeOfDay,
                            st.project.pvpCustomArena
                        };
                        auto layout = PvpArenaGenerator::Generate(tplMap, static_cast<uint64_t>(std::max(1, st.pvpPreviewSeed)));
                        // Clear pre-sealed doorway tiles in the editable map; custom arena runtime seals/unseals gateIds dynamically.
                        for (int32_t y = 20; y <= 24; ++y) {
                            layout.terrain.setBlocked(11, y, false);
                            layout.terrain.setBlocked(12, y, false);
                            layout.terrain.setBlocked(43, y, false);
                            layout.terrain.setBlocked(44, y, false);
                        }
                        layout.terrain.rebuildWalkabilityFromCliffs();
                        ArenaImportSnap after;
                        after.terrain = std::move(layout.terrain);
                        after.interactables = std::move(layout.interactables);
                        after.playableRect = Rect{0.0f, 0.0f, 0.0f, 0.0f};
                        after.cameraBounds = Rect{0.0f, 0.0f, 0.0f, 0.0f};
                        after.playerSlots.clear();
                        static constexpr const char* kSlotColors[6] = {"3894FF", "EE443E", "58B4FF", "FF6E58", "7AD0FF", "FF9278"};
                        for (int si = 0; si < 6; ++si) {
                            PlayerSlotDef ps;
                            ps.id = si + 1;
                            const bool isBlue = (si % 2 == 0);
                            ps.team = isBlue ? 1 : 2;
                            ps.name = isBlue ? std::format("蓝队玩家 {}", (si / 2) + 1) : std::format("红队玩家 {}", (si / 2) + 1);
                            ps.colorHex = kSlotColors[si];
                            ps.startPos = isBlue ? layout.team1Spawns[static_cast<std::size_t>(si / 2)]
                                                 : layout.team2Spawns[static_cast<std::size_t>(si / 2)];
                            ps.computer = (si > 0);
                            ps.active = true;
                            after.playerSlots.push_back(std::move(ps));
                        }
                        after.weather = static_cast<int32_t>(layout.weather);
                        after.timeOfDay = layout.startHour;
                        after.customArena = st.project.pvpCustomArena;
                        after.customArena.enabled = true;
                        after.customArena.displayName = layout.displayName + " (自定义)";
                        after.customArena.team1Spawns = layout.team1Spawns;
                        after.customArena.team2Spawns = layout.team2Spawns;
                        after.customArena.shadowSightPositions = layout.shadowSightPositions;
                        after.customArena.gateIds = std::move(layout.gateIds);

                        auto applySnap = [&st](const ArenaImportSnap& snap) {
                            st.project.terrain = snap.terrain;
                            st.project.interactables = snap.interactables;
                            st.project.playerSlots = snap.playerSlots;
                            st.project.playableRect = snap.playableRect;
                            st.project.cameraBounds = snap.cameraBounds;
                            st.project.initialWeather = snap.weather;
                            st.project.initialTimeOfDay = snap.timeOfDay;
                            st.project.pvpCustomArena = snap.customArena;
                            st.clearSelection();
                            st.renderer.uploadTerrain(st.project.terrain);
                            st.camera.setWorldBounds(0.0f, 0.0f, st.project.terrain.worldWidth(), st.project.terrain.worldHeight());
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) {
                                st.pieSim->setCustomPvpArenaConfig(st.project.pvpCustomArena);
                            }
                        };
                        applySnap(after);
                        st.pvpPreviewArenaIdx = 3;
                        st.showPvpArenaOverlay = true;
                        st.focusCameraOnWorld({28.0f, 22.0f}, 30.0f);
                        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                            std::string("导入竞技场模板: ") + tplName,
                            [applySnap, after]() { applySnap(after); },
                            [applySnap, before]() { applySnap(before); }
                        ));
                        st.statusBanner = std::format("已导入《{}》到画布，可自由编辑并试玩自定义竞技场", tplName);
                    });
            };
            if (ImGui::SmallButton("导入 · 四柱对称 (56x44)")) requestImportArenaTemplate(PvpArenaMap::FourPillars);
            ImGui::SameLine();
            if (ImGui::SmallButton("导入 · 双桥高台 (56x44)")) requestImportArenaTemplate(PvpArenaMap::TwinBridges);
            ImGui::SameLine();
            if (ImGui::SmallButton("导入 · 裂隙祭坛 (56x44)")) requestImportArenaTemplate(PvpArenaMap::CentralAltar);

            ImGui::Separator();

            // ---- 8b. Custom Arena Layout Authoring ----
            if (ImGui::CollapsingHeader("自定义竞技场布局编辑 (出生点 / 暗影之眼 / 准备室大门)", ImGuiTreeNodeFlags_DefaultOpen)) {
                static ImGuiID customArenaEditItem = 0;
                static PvpCustomArenaConfig customArenaEditBefore;
                const PvpCustomArenaConfig customArenaFrameBefore = pa;
                auto commitCustomArena = [&](const PvpCustomArenaConfig& before, const PvpCustomArenaConfig& after) {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "修改自定义 PvP 竞技场布局",
                        [&st, after]() {
                            st.project.pvpCustomArena = after;
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) st.pieSim->setCustomPvpArenaConfig(after);
                        },
                        [&st, before]() {
                            st.project.pvpCustomArena = before;
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) st.pieSim->setCustomPvpArenaConfig(before);
                        }));
                    st.projectDirty = true;
                    syncPvpToPie();
                };
                auto trackCustomArena = [&]() {
                    if (ImGui::IsItemEdited()) {
                        st.projectDirty = true;
                        syncPvpToPie();
                    }
                    TrackImGuiWidgetEdit(customArenaEditItem, customArenaEditBefore, customArenaFrameBefore, pa, commitCustomArena);
                };

                if (ImGui::Checkbox("启用当前地图作为自定义 PvP 竞技场##pvpCustEn", &pa.enabled)) {
                    commitCustomArena(customArenaFrameBefore, pa);
                }
                ImGui::SameLine();
                ImGui::Checkbox("在视口显示 PvP 点位标记##pvpOverlay", &st.showPvpArenaOverlay);

                if (EditorInputStdString("竞技场显示名称##pvpCustName", pa.displayName)) st.projectDirty = true; trackCustomArena();
                ImGui::SetNextItemWidth(160.0f);
                if (ImGui::Combo("默认推荐模式##pvpCustMode", &pa.defaultMode, kPvpModes, 3)) {
                    st.projectDirty = true;
                } trackCustomArena();
                ImGui::SameLine();
                ImGui::SetNextItemWidth(140.0f);
                if (ImGui::SliderInt("单局时长上限(秒)##pvpCustMaxSec", &pa.maxMatchSec, 60, 1800)) {
                    st.projectDirty = true;
                } trackCustomArena();

                // Quick PvP prop placement buttons at camera center
                auto makeUniquePvpInterId = [&](const std::string& prefix) {
                    for (int suffix = static_cast<int>(st.project.interactables.size()) + 1;; ++suffix) {
                        std::string cand = prefix + std::to_string(suffix);
                        bool taken = false;
                        for (const auto& e : st.project.interactables) if (e.id == cand) { taken = true; break; }
                        if (!taken) return cand;
                    }
                };
                if (ImGui::SmallButton("+ 放置视线石柱(阻挡LoS)")) {
                    auto before = st.project.interactables;
                    InteractableDef p;
                    p.id = makeUniquePvpInterId("pvp.pillar_");
                    p.name = "竞技场视线石柱";
                    p.kind = InteractableKind::DestructibleGate;
                    p.pos = {st.camera.target.x, st.camera.target.z};
                    p.radius = 1.55f;
                    p.hp = p.maxHp = 999999.0f;
                    p.blocksPath = true;
                    p.blocksSight = true;
                    p.active = true;
                    st.project.interactables.push_back(std::move(p));
                    PushVectorEdit(st, "放置竞技场视线石柱", &st.project.interactables, before);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 放置准备室大门并绑定")) {
                    auto beforeIn = st.project.interactables;
                    auto beforeCfg = st.project.pvpCustomArena;
                    InteractableDef g;
                    g.id = makeUniquePvpInterId("pvp.arena_gate_");
                    g.name = "准备室大门";
                    g.kind = InteractableKind::DestructibleGate;
                    g.pos = {st.camera.target.x, st.camera.target.z};
                    g.radius = 2.2f;
                    g.hp = g.maxHp = 999999.0f;
                    g.blocksPath = true;
                    g.blocksSight = true;
                    g.active = true;
                    const std::string gid = g.id;
                    st.project.interactables.push_back(std::move(g));
                    st.project.pvpCustomArena.gateIds.push_back(gid);
                    auto afterIn = st.project.interactables;
                    auto afterCfg = st.project.pvpCustomArena;
                    st.projectDirty = true;
                    syncPvpToPie();
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "放置并绑定准备室大门 " + gid,
                        [&st, afterIn, afterCfg]() {
                            st.project.interactables = afterIn;
                            st.project.pvpCustomArena = afterCfg;
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) st.pieSim->setCustomPvpArenaConfig(afterCfg);
                        },
                        [&st, beforeIn, beforeCfg]() {
                            st.project.interactables = beforeIn;
                            st.project.pvpCustomArena = beforeCfg;
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) st.pieSim->setCustomPvpArenaConfig(beforeCfg);
                        }));
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 放置决斗旗帜")) {
                    auto before = st.project.interactables;
                    InteractableDef f;
                    f.id = makeUniquePvpInterId("pvp.duel_flag_");
                    f.name = "决斗旗帜";
                    f.kind = InteractableKind::DuelFlag;
                    f.pos = {st.camera.target.x, st.camera.target.z};
                    f.radius = std::clamp(pb.duelRadius, 6.0f, 48.0f);
                    f.hp = f.maxHp = 999999.0f;
                    f.active = true;
                    st.project.interactables.push_back(std::move(f));
                    PushVectorEdit(st, "放置决斗旗帜", &st.project.interactables, before);
                }

                // Helper for point rows (DragFloat2 + Viewport Pick + Focus)
                auto drawArenaPointRow = [&](const char* label, Vec2& pt, int groupId, int slotIdx, const char* pickTitle) {
                    ImGui::PushID(groupId * 100 + slotIdx);
                    ImGui::SetNextItemWidth(170.0f);
                    const float maxDim = std::max(st.project.terrain.worldWidth(), st.project.terrain.worldHeight());
                    if (ImGui::DragFloat2(label, &pt.x, 0.25f, 0.0f, maxDim, "%.1f")) st.projectDirty = true; trackCustomArena();
                    ImGui::SameLine();
                    if (ImGui::SmallButton("视口点选")) {
                        StartViewportWorldPick(st, std::string("点击地面设置 ") + pickTitle,
                            [&st, groupId, slotIdx, pickTitle](const std::string&, float x, float y) {
                                const auto before = st.project.pvpCustomArena;
                                auto after = before;
                                if (groupId == 1) after.team1Spawns[static_cast<std::size_t>(slotIdx)] = {x, y};
                                else if (groupId == 2) after.team2Spawns[static_cast<std::size_t>(slotIdx)] = {x, y};
                                else if (groupId == 3) after.shadowSightPositions[static_cast<std::size_t>(slotIdx)] = {x, y};
                                st.project.pvpCustomArena = after;
                                st.projectDirty = true;
                                if (st.pieRunning && st.pieSim) st.pieSim->setCustomPvpArenaConfig(after);
                                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                    std::string("视口点选 ") + pickTitle,
                                    [&st, after]() {
                                        st.project.pvpCustomArena = after;
                                        st.projectDirty = true;
                                        if (st.pieRunning && st.pieSim) st.pieSim->setCustomPvpArenaConfig(after);
                                    },
                                    [&st, before]() {
                                        st.project.pvpCustomArena = before;
                                        st.projectDirty = true;
                                        if (st.pieRunning && st.pieSim) st.pieSim->setCustomPvpArenaConfig(before);
                                    }));
                            });
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("定位")) st.focusCameraOnWorld(pt, 18.0f);
                    ImGui::PopID();
                };

                if (ImGui::TreeNodeEx("蓝队 / 红队出生点 (1v1~3v3)", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::TextColored({0.42f, 0.78f, 1.0f, 1.0f}, "蓝队出生点 (Team 1):");
                    for (int i = 0; i < 3; ++i) {
                        std::string lbl = std::format("蓝队 #{}", i + 1);
                        drawArenaPointRow(lbl.c_str(), pa.team1Spawns[static_cast<std::size_t>(i)], 1, i, lbl.c_str());
                    }
                    ImGui::TextColored({1.0f, 0.45f, 0.42f, 1.0f}, "红队出生点 (Team 2):");
                    for (int i = 0; i < 3; ++i) {
                        std::string lbl = std::format("红队 #{}", i + 1);
                        drawArenaPointRow(lbl.c_str(), pa.team2Spawns[static_cast<std::size_t>(i)], 2, i, lbl.c_str());
                    }
                    ImGui::TreePop();
                }
                if (ImGui::TreeNodeEx("暗影之眼刷新点 (2 个反隐水晶点位)", ImGuiTreeNodeFlags_DefaultOpen)) {
                    for (int i = 0; i < 2; ++i) {
                        std::string lbl = std::format("暗影之眼 #{}", i + 1);
                        drawArenaPointRow(lbl.c_str(), pa.shadowSightPositions[static_cast<std::size_t>(i)], 3, i, lbl.c_str());
                    }
                    ImGui::TreePop();
                }
                if (ImGui::TreeNode(std::format("准备室大门绑定 ({} 个已绑定)", pa.gateIds.size()).c_str())) {
                    ImGui::TextDisabled("勾选的城门将在准备室阶段强制关闭并封锁通行，开战倒计时结束自动开启：");
                    int gateCount = 0;
                    for (int ii = 0; ii < static_cast<int>(st.project.interactables.size()); ++ii) {
                        const auto& in = st.project.interactables[static_cast<std::size_t>(ii)];
                        if (in.kind != InteractableKind::DestructibleGate) continue;
                        ++gateCount;
                        auto it = std::find(pa.gateIds.begin(), pa.gateIds.end(), in.id);
                        bool bound = (it != pa.gateIds.end());
                        ImGui::PushID(91000 + ii);
                        std::string chkLbl = std::format("{} ({}) @ ({:.1f}, {:.1f})", in.name, in.id, in.pos.x, in.pos.y);
                        if (ImGui::Checkbox(chkLbl.c_str(), &bound)) {
                            auto before = pa;
                            if (bound) pa.gateIds.push_back(in.id);
                            else pa.gateIds.erase(std::remove(pa.gateIds.begin(), pa.gateIds.end(), in.id), pa.gateIds.end());
                            commitCustomArena(before, pa);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("定位")) st.focusCameraOnWorld(in.pos, 18.0f);
                        ImGui::PopID();
                    }
                    if (gateCount == 0) {
                        ImGui::TextDisabled("（当前地图暂无 DestructibleGate 交互物，可点击上方“+ 放置准备室大门并绑定”）");
                    }
                    // Clean up stale gateIds no longer present in interactables
                    for (int gi = 0; gi < static_cast<int>(pa.gateIds.size()); ++gi) {
                        const std::string& gid = pa.gateIds[static_cast<std::size_t>(gi)];
                        bool exists = false;
                        for (const auto& in : st.project.interactables) if (in.id == gid) { exists = true; break; }
                        if (!exists) {
                            ImGui::PushID(92000 + gi);
                            ImGui::TextColored({1.0f, 0.45f, 0.35f, 1.0f}, "缺失引用: %s", gid.c_str());
                            ImGui::SameLine();
                            if (ImGui::SmallButton("移除")) {
                                auto before = pa;
                                pa.gateIds.erase(pa.gateIds.begin() + gi);
                                commitCustomArena(before, pa);
                                ImGui::PopID();
                                break;
                            }
                            ImGui::PopID();
                        }
                    }
                    ImGui::TreePop();
                }
            }

            // ---- 8c. PvP Balance Config Tuning ----
            if (ImGui::CollapsingHeader("PvP 平衡参数调优 (PvpBalanceConfig)", ImGuiTreeNodeFlags_DefaultOpen)) {
                static ImGuiID pvpBalEditItem = 0;
                static PvpBalanceConfig pvpBalEditBefore;
                const PvpBalanceConfig pvpBalFrameBefore = pb;
                auto commitPvpBalance = [&](const PvpBalanceConfig& before, const PvpBalanceConfig& after) {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "调整 PvP 平衡参数",
                        [&st, after]() {
                            st.project.pvpBalance = after;
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) st.pieSim->pvpBalanceConfig() = after;
                        },
                        [&st, before]() {
                            st.project.pvpBalance = before;
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) st.pieSim->pvpBalanceConfig() = before;
                        }));
                    st.projectDirty = true;
                    syncPvpToPie();
                };
                auto trackPvpBalance = [&]() {
                    if (ImGui::IsItemEdited()) {
                        st.projectDirty = true;
                        syncPvpToPie();
                    }
                    TrackImGuiWidgetEdit(pvpBalEditItem, pvpBalEditBefore, pvpBalFrameBefore, pb, commitPvpBalance);
                };

                const float effDmg0 = ComputePvpDamageMultiplier(pb, 0.0f);
                const float effDmgCap = ComputePvpDamageMultiplier(pb, pb.maxResilienceMitigation);
                const float effHeal0 = ComputePvpHealMultiplier(pb, 0.0f);
                const float effHeal50 = ComputePvpHealMultiplier(pb, 0.50f);
                ImGui::TextColored({0.55f, 0.92f, 1.0f, 1.0f},
                    "实效预览 -> 承伤: x%.2f (0%%韧性) / x%.2f (满韧性%.0f%%) | 治疗: x%.2f (0%%抑制) / x%.2f (50%%抑制)",
                    effDmg0, effDmgCap, pb.maxResilienceMitigation * 100.0f, effHeal0, effHeal50);

                if (ImGui::SmallButton("恢复默认参数##pvpBalDef")) {
                    auto before = pb;
                    pb = PvpBalanceConfig{};
                    commitPvpBalance(before, pb);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("快节奏竞技预设##pvpBalFast")) {
                    auto before = pb;
                    pb = PvpBalanceConfig{};
                    pb.pvpDamageMult = 0.72f;
                    pb.pvpHealMult = 0.78f;
                    pb.arenaPrepTicks = 450;
                    pb.dampeningStartSec = 90.0f;
                    pb.dampeningStepSec = 8.0f;
                    pb.dampeningStepPct = 0.03f;
                    pb.shadowSightSpawnSec = 60.0f;
                    commitPvpBalance(before, pb);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("怀旧高爆发预设##pvpBalBurst")) {
                    auto before = pb;
                    pb = PvpBalanceConfig{};
                    pb.pvpDamageMult = 0.85f;
                    pb.pvpHealMult = 0.90f;
                    pb.pvpCritDamageMult = 1.0f;
                    pb.maxResilienceMitigation = 0.30f;
                    pb.maxHardCcSec = 8.0f;
                    commitPvpBalance(before, pb);
                }

                if (ImGui::TreeNodeEx("伤害、治疗与韧性系数", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::SliderFloat("PvP 全局伤害倍率", &pb.pvpDamageMult, 0.25f, 1.50f, "%.2fx"); trackPvpBalance();
                    ImGui::SliderFloat("PvP 全局治疗/护盾倍率", &pb.pvpHealMult, 0.25f, 1.50f, "%.2fx"); trackPvpBalance();
                    ImGui::SliderFloat("PvP 暴击伤害额外缩放", &pb.pvpCritDamageMult, 0.50f, 1.25f, "%.2fx"); trackPvpBalance();
                    ImGui::SliderFloat("韧性最高减伤上限", &pb.maxResilienceMitigation, 0.0f, 0.75f, "%.2f"); trackPvpBalance();
                    ImGui::SliderInt("PvP 强战斗保底(ticks, 30=1s)", &pb.pvpCombatHoldTicks, 30, 450); trackPvpBalance();
                    ImGui::TreePop();
                }
                if (ImGui::TreeNode("控制递减、破控与角斗士徽章")) {
                    ImGui::SliderFloat("单次硬控基础时长上限(秒)", &pb.maxHardCcSec, 1.0f, 12.0f, "%.1fs"); trackPvpBalance();
                    ImGui::SliderFloat("伤害破控阈值(占最大生命)", &pb.breakOnDamageHpPct, 0.01f, 0.30f, "%.2f"); trackPvpBalance();
                    ImGui::SliderInt("徽章冷却(ticks, 3600=120s)", &pb.trinketCooldownTicks, 300, 7200); trackPvpBalance();
                    ImGui::SliderInt("徽章解控免控窗(ticks)", &pb.trinketCcImmunityTicks, 1, 90); trackPvpBalance();
                    ImGui::TreePop();
                }
                if (ImGui::TreeNode("抑制机制、暗影之眼与反隐侦测")) {
                    ImGui::SliderFloat("抑制起始时间(秒)", &pb.dampeningStartSec, 30.0f, 600.0f, "%.0fs"); trackPvpBalance();
                    ImGui::SliderFloat("抑制递增间隔(秒)", &pb.dampeningStepSec, 2.0f, 60.0f, "%.0fs"); trackPvpBalance();
                    ImGui::SliderFloat("每次抑制增加幅度", &pb.dampeningStepPct, 0.005f, 0.10f, "%.3f"); trackPvpBalance();
                    ImGui::SliderFloat("暗影之眼首次刷新(秒)", &pb.shadowSightSpawnSec, 15.0f, 300.0f, "%.0fs"); trackPvpBalance();
                    ImGui::SliderFloat("暗影之眼后续刷新间隔(秒)", &pb.shadowSightIntervalSec, 15.0f, 300.0f, "%.0fs"); trackPvpBalance();
                    ImGui::SliderFloat("暗影之眼持续时间(秒)", &pb.shadowSightDurationSec, 5.0f, 60.0f, "%.0fs"); trackPvpBalance();
                    ImGui::SliderFloat("暗影之眼反隐半径(米)", &pb.shadowSightDetectRadius, 6.0f, 40.0f, "%.1fm"); trackPvpBalance();
                    ImGui::SliderFloat("基础反潜行半径(米)", &pb.stealthBaseDetectRadius, 2.0f, 12.0f, "%.1fm"); trackPvpBalance();
                    ImGui::TreePop();
                }
                if (ImGui::TreeNode("准备室、野外决斗与公平属性模板")) {
                    ImGui::SliderInt("准备室倒计时(ticks, 900=30s)", &pb.arenaPrepTicks, 90, 1800); trackPvpBalance();
                    ImGui::SliderInt("全员就绪缩短至(ticks, 90=3s)", &pb.arenaReadyShortenTicks, 30, 300); trackPvpBalance();
                    ImGui::SliderFloat("决斗最大发起距离(米)", &pb.duelMaxRequestDist, 5.0f, 40.0f, "%.1fm"); trackPvpBalance();
                    ImGui::SliderFloat("决斗圈半径(米)", &pb.duelRadius, 8.0f, 48.0f, "%.1fm"); trackPvpBalance();
                    ImGui::SliderInt("决斗邀请超时(ticks)", &pb.duelInviteTimeoutTicks, 150, 1800); trackPvpBalance();
                    ImGui::SliderInt("决斗开战倒计时(ticks)", &pb.duelCountdownTicks, 30, 300); trackPvpBalance();
                    ImGui::SliderInt("离开决斗圈判负时长(ticks)", &pb.duelOutOfBoundsTicks, 90, 900); trackPvpBalance();
                    if (ImGui::Checkbox("竞技场默认启用公平属性模板##pbNormDef", &pb.normalizeGearInArena)) {
                        commitPvpBalance(pvpBalFrameBefore, pb);
                    }
                    ImGui::SliderInt("公平模板统一等级", &pb.normalizedArenaLevel, 1, 60); trackPvpBalance();
                    ImGui::SliderInt("公平模板装备等级", &pb.normalizedItemLevel, 40, 120); trackPvpBalance();
                    ImGui::SliderFloat("公平模板基础韧性", &pb.normalizedArenaResilience, 0.0f, 0.75f, "%.2f"); trackPvpBalance();
                    ImGui::TreePop();
                }
            }

            // ---- 8d. PvP T4/T5 Set & Weapon Reward Catalog + Milestones Visual Editor ----
            if (ImGui::CollapsingHeader("PvP 奖励与 T4/T5 套装军需配置 (PvpRewardConfig)", ImGuiTreeNodeFlags_DefaultOpen)) {
                PvpRewardConfig& pr = st.project.pvpRewards;
                static ImGuiID pvpRewEditItem = 0;
                static PvpRewardConfig pvpRewEditBefore;
                const PvpRewardConfig pvpRewFrameBefore = pr;
                auto commitPvpRewards = [&](const PvpRewardConfig& before, const PvpRewardConfig& after, const char* desc = "修改 PvP 奖励配置") {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        desc,
                        [&st, after]() {
                            st.project.pvpRewards = after;
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) st.pieSim->setPvpRewardConfig(after);
                        },
                        [&st, before]() {
                            st.project.pvpRewards = before;
                            st.projectDirty = true;
                            if (st.pieRunning && st.pieSim) st.pieSim->setPvpRewardConfig(before);
                        }));
                    st.projectDirty = true;
                    syncPvpToPie();
                };
                auto trackPvpRewards = [&]() {
                    if (ImGui::IsItemEdited()) {
                        st.projectDirty = true;
                        syncPvpToPie();
                    }
                    TrackImGuiWidgetEdit(pvpRewEditItem, pvpRewEditBefore, pvpRewFrameBefore, pr,
                                         [&](const PvpRewardConfig& b, const PvpRewardConfig& a) { commitPvpRewards(b, a); });
                };

                // 8d-1: Per-match honor & rating payouts
                if (ImGui::TreeNodeEx("单局荣誉与竞技场评分奖励数值", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::DragInt("竞技场胜利荣誉##prWinH", &pr.arenaWinHonor, 5.0f, 0, 5000); trackPvpRewards();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::DragInt("平局荣誉##prDrawH", &pr.arenaDrawHonor, 5.0f, 0, 5000); trackPvpRewards();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::DragInt("失败参与荣誉##prLossH", &pr.arenaLossHonor, 5.0f, 0, 5000); trackPvpRewards();

                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::DragInt("胜利评分(+##prWinR", &pr.arenaWinRating, 1.0f, 0, 200); trackPvpRewards();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::DragInt("失败扣分(-##prLossR", &pr.arenaLossRating, 1.0f, -200, 0); trackPvpRewards();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::DragInt("决斗胜利荣誉##prDuelW", &pr.duelWinHonor, 5.0f, 0, 2000); trackPvpRewards();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::DragInt("决斗失败荣誉##prDuelL", &pr.duelLossHonor, 5.0f, 0, 2000); trackPvpRewards();

                    if (ImGui::SmallButton("恢复默认单局奖励数值##prResetRates")) {
                        auto before = pr;
                        PvpRewardConfig def;
                        pr.arenaWinHonor = def.arenaWinHonor;
                        pr.arenaDrawHonor = def.arenaDrawHonor;
                        pr.arenaLossHonor = def.arenaLossHonor;
                        pr.arenaWinRating = def.arenaWinRating;
                        pr.arenaLossRating = def.arenaLossRating;
                        pr.duelWinHonor = def.duelWinHonor;
                        pr.duelLossHonor = def.duelLossHonor;
                        commitPvpRewards(before, pr, "恢复默认 PvP 单局奖励数值");
                    }
                    ImGui::TreePop();
                }

                // 8d-2: Season Milestones Editor
                if (ImGui::TreeNode(std::format("赛季里程碑直发奖励（{} · {} 档）",
                                                pr.customizeMilestones ? "已自定义" : "使用内置默认",
                                                (pr.customizeMilestones ? pr.milestones : GetPvpMilestoneDefs()).size()).c_str())) {
                    if (!pr.customizeMilestones) {
                        ImGui::TextDisabled("当前使用引擎内置 4 档里程碑（1胜T4武器 / 3胜T4防具 / 6胜T5武器 / 10胜T5防具）。");
                        if (ImGui::SmallButton("启用自定义里程碑编辑##prEnMs")) {
                            auto before = pr;
                            pr.customizeMilestones = true;
                            pr.milestones = GetPvpMilestoneDefs();
                            commitPvpRewards(before, pr, "启用自定义 PvP 里程碑");
                        }
                    } else {
                        if (ImGui::SmallButton("+ 新增里程碑##prAddMs")) {
                            auto before = pr;
                            PvpMilestoneDef m;
                            m.id = std::format("pvp.milestone.custom_{}", pr.milestones.size() + 1);
                            m.titleZh = "自定义赛季里程碑";
                            m.descZh = "达成胜场或评分目标后免费领取专属 PvP 装备。";
                            m.tier = 4;
                            m.grantsWeapon = true;
                            m.reqWins = 2;
                            m.reqRating = 0;
                            pr.milestones.push_back(std::move(m));
                            commitPvpRewards(before, pr, "新增 PvP 里程碑");
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("恢复默认 4 档里程碑##prResetMs")) {
                            auto before = pr;
                            pr.customizeMilestones = false;
                            pr.milestones.clear();
                            commitPvpRewards(before, pr, "恢复默认 PvP 里程碑");
                        }

                        static int sAddMsItemIdx = 0;
                        const auto itemRecs = st.project.objectDb.listByKind("item");
                        for (int mi = 0; mi < static_cast<int>(pr.milestones.size()); ++mi) {
                            auto& ms = pr.milestones[static_cast<std::size_t>(mi)];
                            ImGui::PushID(95000 + mi);
                            const std::string hdr = std::format("#{} {} [T{} · 胜场{} / 分≥{}]###msNode{}",
                                                                mi + 1, ms.titleZh, ms.tier, ms.reqWins, ms.reqRating, mi);
                            bool open = ImGui::TreeNode(hdr.c_str());
                            ImGui::SameLine();
                            if (ImGui::SmallButton("删除")) {
                                auto before = pr;
                                pr.milestones.erase(pr.milestones.begin() + mi);
                                commitPvpRewards(before, pr, "删除 PvP 里程碑");
                                if (open) ImGui::TreePop();
                                ImGui::PopID();
                                break;
                            }
                            if (open) {
                                if (EditorInputStdString("里程碑 ID##msId", ms.id)) st.projectDirty = true; trackPvpRewards();
                                if (EditorInputStdString("标题##msTitle", ms.titleZh)) st.projectDirty = true; trackPvpRewards();
                                if (EditorInputStdString("描述##msDesc", ms.descZh)) st.projectDirty = true; trackPvpRewards();
                                ImGui::SetNextItemWidth(100.0f);
                                int tierChoice = (ms.tier == 5) ? 1 : 0;
                                static const char* kTierOpts[] = {"T4 角斗士", "T5 残酷角斗士"};
                                if (ImGui::Combo("档位##msTier", &tierChoice, kTierOpts, 2)) {
                                    auto before = pr;
                                    ms.tier = (tierChoice == 1) ? 5 : 4;
                                    commitPvpRewards(before, pr, "修改里程碑档位");
                                }
                                ImGui::SameLine();
                                int grantKind = ms.grantsWeapon ? 0 : 1;
                                static const char* kGrantOpts[] = {"按职业发 PvP 武器", "按职业发 2 件防具"};
                                ImGui::SetNextItemWidth(160.0f);
                                if (ImGui::Combo("默认发奖##msGrant", &grantKind, kGrantOpts, 2)) {
                                    auto before = pr;
                                    ms.grantsWeapon = (grantKind == 0);
                                    commitPvpRewards(before, pr, "修改里程碑发奖类型");
                                }
                                ImGui::SetNextItemWidth(110.0f);
                                ImGui::DragInt("要求胜场##msWins", &ms.reqWins, 1.0f, 0, 200); trackPvpRewards();
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(120.0f);
                                ImGui::DragInt("或要求最高分(0=禁用)##msRat", &ms.reqRating, 10.0f, 0, 3500); trackPvpRewards();

                                // Optional explicit custom item overrides
                                ImGui::TextDisabled("自定义固定发放物品（留空则按玩家英雄职业自动发放对应 T4/T5 武器或防具）：");
                                for (int ci = 0; ci < static_cast<int>(ms.customItemIds.size()); ++ci) {
                                    ImGui::PushID(ci);
                                    const std::string& cid = ms.customItemIds[static_cast<std::size_t>(ci)];
                                    ImGui::BulletText("%s", cid.c_str());
                                    ImGui::SameLine();
                                    if (ImGui::SmallButton("移除")) {
                                        auto before = pr;
                                        ms.customItemIds.erase(ms.customItemIds.begin() + ci);
                                        commitPvpRewards(before, pr, "移除里程碑自定义物品");
                                        ImGui::PopID();
                                        break;
                                    }
                                    ImGui::PopID();
                                }
                                if (!itemRecs.empty()) {
                                    sAddMsItemIdx = std::clamp(sAddMsItemIdx, 0, static_cast<int>(itemRecs.size()) - 1);
                                    ImGui::SetNextItemWidth(240.0f);
                                    if (ImGui::BeginCombo("选择物品##msAddPick", itemRecs[static_cast<std::size_t>(sAddMsItemIdx)]->id.c_str())) {
                                        for (int ii = 0; ii < static_cast<int>(itemRecs.size()); ++ii) {
                                            bool sel = (sAddMsItemIdx == ii);
                                            if (ImGui::Selectable(itemRecs[static_cast<std::size_t>(ii)]->id.c_str(), sel)) sAddMsItemIdx = ii;
                                        }
                                        ImGui::EndCombo();
                                    }
                                    ImGui::SameLine();
                                    if (ImGui::SmallButton("+ 添加物品##msAddBtn")) {
                                        auto before = pr;
                                        ms.customItemIds.push_back(itemRecs[static_cast<std::size_t>(sAddMsItemIdx)]->id);
                                        commitPvpRewards(before, pr, "添加里程碑自定义物品");
                                    }
                                }
                                ImGui::TreePop();
                            }
                            ImGui::PopID();
                        }
                    }
                    ImGui::TreePop();
                }

                // 8d-3: T4/T5 Honor Exchange Catalog Editor
                const auto& viewCatalog = pr.customizeCatalog ? pr.catalog : GetPvpRewardCatalog();
                if (ImGui::TreeNode(std::format("T4 / T5 PvP 荣誉兑换目录（{} · {} 件）",
                                                pr.customizeCatalog ? "已自定义" : "内置默认 72 件",
                                                viewCatalog.size()).c_str())) {
                    if (!pr.customizeCatalog) {
                        ImGui::TextDisabled("当前使用引擎内置 72 件 T4 角斗士（48 防具 + 12 武器）与 T5 残酷角斗士（48 防具 + 12 武器）兑换目录。");
                        if (ImGui::SmallButton("启用自定义兑换目录编辑##prEnCat")) {
                            auto before = pr;
                            pr.customizeCatalog = true;
                            pr.catalog = GetPvpRewardCatalog();
                            commitPvpRewards(before, pr, "启用自定义 PvP 兑换目录");
                        }
                    } else {
                        // Batch helpers & Add-item picker
                        if (ImGui::SmallButton("全部荣誉价 ×0.5（测试折扣）##prDisc")) {
                            auto before = pr;
                            for (auto& e : pr.catalog) e.honorCost = std::max(10, e.honorCost / 2);
                            commitPvpRewards(before, pr, "PvP 兑换价格减半");
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("取消全部评分门槛##prNoRat")) {
                            auto before = pr;
                            for (auto& e : pr.catalog) { e.minRating = 0; e.minWinsUnlock = 0; }
                            commitPvpRewards(before, pr, "取消全部 PvP 评分门槛");
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("恢复默认 72 件目录##prResetCat")) {
                            auto before = pr;
                            pr.customizeCatalog = false;
                            pr.catalog.clear();
                            commitPvpRewards(before, pr, "恢复默认 PvP 兑换目录");
                        }

                        // Add arbitrary item from ObjectDB into PvP catalog
                        static int sAddCatItemIdx = 0;
                        static int sAddCatTier = 0;
                        static int sAddCatHonor = 500;
                        const auto itemRecs = st.project.objectDb.listByKind("item");
                        if (!itemRecs.empty()) {
                            sAddCatItemIdx = std::clamp(sAddCatItemIdx, 0, static_cast<int>(itemRecs.size()) - 1);
                            ImGui::SetNextItemWidth(220.0f);
                            if (ImGui::BeginCombo("添加物品##prAddCatPick", itemRecs[static_cast<std::size_t>(sAddCatItemIdx)]->id.c_str())) {
                                for (int ii = 0; ii < static_cast<int>(itemRecs.size()); ++ii) {
                                    bool sel = (sAddCatItemIdx == ii);
                                    if (ImGui::Selectable(itemRecs[static_cast<std::size_t>(ii)]->id.c_str(), sel)) sAddCatItemIdx = ii;
                                }
                                ImGui::EndCombo();
                            }
                            ImGui::SameLine();
                            ImGui::SetNextItemWidth(76.0f);
                            static const char* kAddTiers[] = {"T4", "T5"};
                            ImGui::Combo("##prAddTier", &sAddCatTier, kAddTiers, 2);
                            ImGui::SameLine();
                            ImGui::SetNextItemWidth(90.0f);
                            ImGui::DragInt("荣誉##prAddH", &sAddCatHonor, 10.0f, 0, 10000);
                            ImGui::SameLine();
                            if (ImGui::SmallButton("+ 加入兑换目录##prAddCatBtn")) {
                                const std::string& addId = itemRecs[static_cast<std::size_t>(sAddCatItemIdx)]->id;
                                auto before = pr;
                                PvpRewardEntry ne;
                                ne.itemId = addId;
                                ne.tier = (sAddCatTier == 1) ? 5 : 4;
                                ne.honorCost = std::max(0, sAddCatHonor);
                                ne.minRating = (ne.tier == 5) ? 1600 : 0;
                                ne.minWinsUnlock = (ne.tier == 5) ? 5 : 0;
                                const auto bakedTmp = st.project.objectDb.bake();
                                if (const auto* ip = bakedTmp.getItemById(ProtoId(addId))) {
                                    ne.setId = ip->setIdStr;
                                    ne.armorClass = (ip->armorClass != ArmorClass::None) ? ip->armorClass : ArmorClass::Plate;
                                    ne.isWeapon = (ip->equipSlot == EquipSlot::MainHand || ip->equipSlot == EquipSlot::OffHand);
                                }
                                pr.catalog.push_back(std::move(ne));
                                commitPvpRewards(before, pr, "添加自定义 PvP 兑换物品");
                            }
                        }

                        // Filter bar
                        static int sCatTierF = 0;  // 0=全部, 1=T4, 2=T5
                        static int sCatKindF = 0;  // 0=全部, 1=武器, 2=防具
                        static const char* kCatTierF[] = {"全部档位", "仅 T4", "仅 T5"};
                        static const char* kCatKindF[] = {"全部类型", "仅武器/副手", "仅防具"};
                        ImGui::SetNextItemWidth(110.0f);
                        ImGui::Combo("档位筛选##prTF", &sCatTierF, kCatTierF, 3);
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(120.0f);
                        ImGui::Combo("类型筛选##prKF", &sCatKindF, kCatKindF, 3);

                        if (ImGui::BeginChild("##PvpCatEditList", ImVec2(0.0f, 260.0f), true)) {
                            if (ImGui::BeginTable("##PvpCatTbl", 7, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                                ImGui::TableSetupColumn("物品 ID", ImGuiTableColumnFlags_WidthStretch, 2.2f);
                                ImGui::TableSetupColumn("档", ImGuiTableColumnFlags_WidthFixed, 42.0f);
                                ImGui::TableSetupColumn("武器", ImGuiTableColumnFlags_WidthFixed, 38.0f);
                                ImGui::TableSetupColumn("荣誉价", ImGuiTableColumnFlags_WidthFixed, 68.0f);
                                ImGui::TableSetupColumn("评分门槛", ImGuiTableColumnFlags_WidthFixed, 72.0f);
                                ImGui::TableSetupColumn("胜场保底", ImGuiTableColumnFlags_WidthFixed, 62.0f);
                                ImGui::TableSetupColumn("操作", ImGuiTableColumnFlags_WidthFixed, 42.0f);
                                ImGui::TableHeadersRow();

                                for (int ci = 0; ci < static_cast<int>(pr.catalog.size()); ++ci) {
                                    auto& e = pr.catalog[static_cast<std::size_t>(ci)];
                                    if (sCatTierF == 1 && e.tier != 4) continue;
                                    if (sCatTierF == 2 && e.tier != 5) continue;
                                    if (sCatKindF == 1 && !e.isWeapon) continue;
                                    if (sCatKindF == 2 && e.isWeapon) continue;

                                    ImGui::TableNextRow();
                                    ImGui::PushID(96000 + ci);
                                    ImGui::TableSetColumnIndex(0);
                                    ImGui::TextUnformatted(e.itemId.c_str());
                                    ImGui::TableSetColumnIndex(1);
                                    ImGui::SetNextItemWidth(-1.0f);
                                    if (ImGui::DragInt("##t", &e.tier, 0.2f, 4, 5, "T%d")) st.projectDirty = true; trackPvpRewards();
                                    ImGui::TableSetColumnIndex(2);
                                    if (ImGui::Checkbox("##w", &e.isWeapon)) commitPvpRewards(pvpRewFrameBefore, pr, "切换 PvP 物品武器标记");
                                    ImGui::TableSetColumnIndex(3);
                                    ImGui::SetNextItemWidth(-1.0f);
                                    if (ImGui::DragInt("##hc", &e.honorCost, 10.0f, 0, 20000)) st.projectDirty = true; trackPvpRewards();
                                    ImGui::TableSetColumnIndex(4);
                                    ImGui::SetNextItemWidth(-1.0f);
                                    if (ImGui::DragInt("##mr", &e.minRating, 10.0f, 0, 3500)) st.projectDirty = true; trackPvpRewards();
                                    ImGui::TableSetColumnIndex(5);
                                    ImGui::SetNextItemWidth(-1.0f);
                                    if (ImGui::DragInt("##mw", &e.minWinsUnlock, 1.0f, 0, 200)) st.projectDirty = true; trackPvpRewards();
                                    ImGui::TableSetColumnIndex(6);
                                    if (ImGui::SmallButton("删")) {
                                        auto before = pr;
                                        pr.catalog.erase(pr.catalog.begin() + ci);
                                        commitPvpRewards(before, pr, "删除 PvP 兑换条目");
                                        ImGui::PopID();
                                        break;
                                    }
                                    ImGui::PopID();
                                }
                                ImGui::EndTable();
                            }
                        }
                        ImGui::EndChild();
                    }
                    ImGui::TreePop();
                }
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (s_pieOpenSaveDlg) {
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGuiWindowFlags dlgFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize;
        if (ImGui::Begin("PIE存档提示##PieSaveLoadResultWindow", &s_pieOpenSaveDlg, dlgFlags)) {
            const bool failed = (s_pieSaveDlgTitle.find("失败") != std::string::npos);
            ImGui::TextColored(failed ? ImVec4(0.95f, 0.42f, 0.38f, 1.0f) : ImVec4(0.42f, 0.95f, 0.55f, 1.0f),
                               "%s", s_pieSaveDlgTitle.c_str());
            ImGui::Separator();
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 380.0f);
            ImGui::TextUnformatted(s_pieSaveDlgBody.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Dummy(ImVec2(0.0f, 8.0f));
            if (ImGui::Button("确定", ImVec2(120.0f, 28.0f))) {
                s_pieOpenSaveDlg = false;
            }
        }
        ImGui::End();
    }
    ImGui::End();
}

void DrawHeroRpgInspectorWindow(EditorState& st) {
    if (!ImGui::Begin(kWinHeroRpg)) {
        ImGui::End();
        return;
    }
    if (!st.pieRunning || !st.pieSim) {
        ImGui::TextDisabled("点击顶部“▶ 启动试玩 (F5)”后，即可在此实时操作英雄属性、装备附魔、背包合成、技能书、天赋树与 RTS 建造科技。");
        ImGui::End();
        return;
    }

    ImGui::TextColored({1.0f, 0.85f, 0.2f, 1.0f}, "金币: %d", st.pieSim->getGold(1));
    ImGui::SameLine(0.0f, 12.0f);
    ImGui::TextColored({0.4f, 0.92f, 0.45f, 1.0f}, "木材: %d", st.pieSim->getLumber(1));
    ImGui::SameLine(0.0f, 12.0f);
    ImGui::TextColored({0.55f, 0.85f, 1.0f, 1.0f}, "人口: %d/%d", st.pieSim->getFoodUsed(1), st.pieSim->getFoodCap(1));
    ImGui::SameLine(0.0f, 12.0f);
    if (ImGui::SmallButton("+500金币(测试)")) {
        st.pieSim->addGold(1, 500);
        st.pieSim->addLumber(1, 200);
        st.audio.playSfx("sfx.gold", 0.7f);
    }

    EntityHandle target = kInvalidEntity;
    if (!st.pieSelectedUnits.empty()) target = *st.pieSelectedUnits.begin();
    else {
        for (EntityHandle h : st.pieSim->allAliveUnits()) {
            if (st.pieSim->getUnitProtoId(h) == "unit.base.hero") { target = h; break; }
        }
    }

    auto viewOpt = st.pieSim->inspectUnit(target);
    if (!viewOpt) {
        ImGui::TextDisabled("请在 3D 视口左键点击选中任意单位或英雄。");
        ImGui::End();
        DrawWowDialogueWindow(st.pieDialogueState, *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
        return;
    }
    const auto& v = *viewOpt;

    struct ClassBtn { const char* id; const char* name; };
    static constexpr ClassBtn kClasses[9] = {
        {"mage", "法师"}, {"priest", "牧师"}, {"warrior", "战士"}, {"rogue", "盗贼"},
        {"warlock", "术士"}, {"paladin", "圣骑士"}, {"druid", "德鲁伊"}, {"shaman", "萨满"}, {"hunter", "猎人"}
    };
    ImGui::TextDisabled("召唤职业:");
    for (int i = 0; i < 9; ++i) {
        ImGui::SameLine();
        if (ImGui::SmallButton(kClasses[i].name)) {
            EntityHandle nh = st.pieSim->spawnHeroClass(1, kClasses[i].id, 23.0f, 14.0f + (i % 4) * 1.2f);
            if (nh.valid()) { st.pieSelectedUnits.clear(); st.pieSelectedUnits.insert(nh); }
        }
    }
    ImGui::Separator();

    if (v.isHero) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(5.0f, 4.0f));
        auto drawWowToggle = [&](const char* label, bool& flag, bool highlightGold, const char* tip) {
            if (flag) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.48f, 0.12f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.84f, 0.60f, 0.16f, 1.0f));
            } else if (highlightGold) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.54f, 0.34f, 0.08f, 0.95f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.72f, 0.46f, 0.12f, 1.0f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.17f, 0.11f, 0.94f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.38f, 0.27f, 0.14f, 0.98f));
            }
            if (ImGui::SmallButton(label)) {
                flag = !flag;
                st.audio.playSfx("sfx.click", 0.65f);
            }
            ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered() && tip) ImGui::SetTooltip("%s", tip);
        };
        drawWowToggle("角色纸娃娃 [C]", st.pieShowCharSheet, false, "打开魔兽风角色装备纸娃娃、3D旋转预览与六系抗性 [C]");
        ImGui::SameLine();
        std::string bagBtn = std::format("典藏背包 [I] ({}/{})", v.bagUsed, v.bagCapacity);
        drawWowToggle(bagBtn.c_str(), st.pieShowBag, false, "打开魔兽风青铜金框60格背包（筛选/出售垃圾/双卡对比） [I]");
        ImGui::SameLine();
        std::string talBtn = v.talentPoints > 0 ? std::format("专精天赋* [T] ({})", v.talentPoints) : "专精天赋 [T]";
        drawWowToggle(talBtn.c_str(), st.pieShowTalentTree, v.talentPoints > 0, "打开魔兽风图标化职业专精天赋树 [T]");
        ImGui::SameLine();
        std::string spBtn = v.skillPoints > 0 ? std::format("法术书* [K] ({})", v.skillPoints) : "法术书 [K]";
        drawWowToggle(spBtn.c_str(), st.pieShowSpellbook, v.skillPoints > 0, "打开魔兽风双页典籍法术书与技能升级对比 [K]");
        ImGui::SameLine();
        drawWowToggle("商行 [B]", st.pieShowShop, false, "打开魔兽风青铜金框 NPC 商店与快捷出售 [B]");
        ImGui::SameLine();
        drawWowToggle("附魔商 [Shift+E]", st.pieShowEnchanter, false, "打开附魔商人：分解装备为附魔/宝石材料，并消耗材料附魔或镶嵌宝石");
        ImGui::SameLine();
        drawWowToggle("任务 [J]", st.pieShowQuestLog, false, "打开魔兽风双页典籍任务日志与目标追踪 [J]");
        ImGui::SameLine();
        drawWowToggle("秘境 [P]", st.pieShowDungeon, false, "打开魔兽风史诗钥石与随机副本大厅 [P]");
        ImGui::SameLine();
        drawWowToggle("竞技 [Shift+H]", st.pieShowPvp, st.pieSim->pvpMatchState().active, "打开 PvP 竞技场与决斗大厅（1v1/2v2/3v3、公平模板、AI 补位） [Shift+H]");
        ImGui::SameLine();
        drawWowToggle("要塞 [N]", st.pieShowRts, false, "打开魔兽风青铜金框要塞指挥厅（建造/农民/训练/科技树） [N]");
        ImGui::SameLine();
        drawWowToggle("声望 [U]", st.pieShowReputation, false, "打开声望面板：阵营声望值 / 8 阶阶层 / 商店折扣 [U]");
        ImGui::SameLine();
        drawWowToggle("坐骑 [Y]", st.pieShowMount, false, "打开坐骑收藏：查看解锁条件并召唤/收起坐骑（PIE 内按 G 快速切换） [Y]");
        ImGui::SameLine();
        drawWowToggle("雕文/符文 [O]", st.pieShowGlyph, false, "打开雕文与符文面板：铭刻/取下雕文，为装备孔镶嵌/取下符文 [O]");
        if (!st.pieSim->dialogues().empty()) {
            ImGui::SameLine();
            bool dlgOpen = st.pieSim->activeDialogue().open;
            if (dlgOpen) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.48f, 0.12f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.84f, 0.60f, 0.16f, 1.0f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.17f, 0.11f, 0.94f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.38f, 0.27f, 0.14f, 0.98f));
            }
            if (ImGui::SmallButton("对话")) {
                if (dlgOpen) st.pieSim->closeDialogue();
                else st.pieSim->openDialogue(target, st.pieSim->dialogues()[0].id);
                st.audio.playSfx("sfx.click", 0.65f);
            }
            ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("打开魔兽风青铜羊皮纸 NPC 多分支对话卷轴（含立绘、条件高亮与任务/奖励预览）");
        }
        ImGui::PopStyleVar();
        ImGui::Separator();
    }

    if (ImGui::BeginTabBar("HeroRpgTabs")) {
        if (ImGui::BeginTabItem("属性与成长")) {
            ImGui::Columns(2, "AttrCols", true);
            const auto* upProto = st.pieSim->objectDB().getUnitById(ProtoId(v.protoId));
            auto ptTex = st.renderer.getHdPortraitTexture(upProto ? upProto->modelKind : "hero");
            if (ptTex) { ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(ptTex)), ImVec2(56, 56)); ImGui::SameLine(); }
            ImGui::Text("%s [%s] 玩家%d", v.displayName.c_str(), HeroClassNameZh(v.heroClass), v.owner);
            if (v.isHero) {
                ImGui::TextColored({1.0f, 0.85f, 0.25f, 1.0f}, "Lv.%d (经验 %d/%d) 技能点:%d 天赋点:%d",
                                   v.heroLevel, v.heroExp, v.expToNext, v.skillPoints, v.talentPoints);
                if (v.heroLevel >= (st.pieSim ? st.pieSim->heroMaxLevel() : SimWorld::kHeroMaxLevel)) {
                    ImGui::TextColored({0.55f, 0.9f, 1.0f, 1.0f}, "已达最高等级 %d 级", (st.pieSim ? st.pieSim->heroMaxLevel() : SimWorld::kHeroMaxLevel));
                } else if (v.heroLevel >= (st.pieSim ? st.pieSim->openWorldHeroMaxLevel() : SimWorld::kOpenWorldHeroMaxLevel) &&
                           (!st.pieSim || st.pieSim->getDungeonLevel() == 0)) {
                    ImGui::TextColored({1.0f, 0.75f, 0.35f, 1.0f}, "开放地图最高 %d 级，进入副本可继续升级至 %d 级",
                                       (st.pieSim ? st.pieSim->openWorldHeroMaxLevel() : SimWorld::kOpenWorldHeroMaxLevel), (st.pieSim ? st.pieSim->heroMaxLevel() : SimWorld::kHeroMaxLevel));
                }
                if (ImGui::SmallButton("+120 经验")) st.pieSim->addHeroExp(target, 120);
            }
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.18f, 0.72f, 0.26f, 1.0f));
            ImGui::ProgressBar(v.hp / std::max(v.maxHp, 1.0f), ImVec2(-1, 18), std::format("生命 {:.0f}/{:.0f}", v.hp, v.maxHp).c_str());
            ImGui::PopStyleColor();
            if (v.maxMana > 0.0f) {
                Color4 rc = ResourceTypeColor(v.resourceType);
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(rc.r, rc.g, rc.b, 1.0f));
                ImGui::ProgressBar(v.mana / std::max(v.maxMana, 1.0f), ImVec2(-1, 18),
                                   std::format("{} {:.0f}/{:.0f}", ResourceTypeNameZh(v.resourceType), v.mana, v.maxMana).c_str());
                ImGui::PopStyleColor();
            }
            ImGui::NextColumn();
            ImGui::Text("攻击: %.0f~%.0f | 攻速: %.2f | DPS: %.1f", v.minDamage, v.maxDamage, v.attacksPerSec, v.expectedDps);
            ImGui::Text("攻强: %.0f | 法伤: %.0f | 法强: %.0f%%", v.attackPower, v.spellDamage, v.spellPower * 100.0f);
            ImGui::Text("护甲: %.1f | 法抗: %.0f%% | 移速: %.2f | 暴击: %.0f%%", v.armor, v.magicResist * 100.0f, v.moveSpeed, v.critChance * 100.0f);
            ImGui::Columns(1);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("法术技能书")) {
            for (int i = 0; i < static_cast<int>(v.abilities.size()); ++i) {
                const auto& ab = v.abilities[static_cast<std::size_t>(i)];
                ImGui::PushID(i);
                ImGui::Text("[%s] %s Lv.%d/%d (蓝:%.0f)", ab.hotkey.c_str(), ab.displayName.c_str(), ab.level, ab.maxLevel, ab.manaCost);
                ImGui::SameLine();
                if (ab.targetType == "point_ground") {
                    if (ImGui::SmallButton("选点释放")) st.piePendingCastSlot = i;
                } else {
                    if (ImGui::SmallButton("立即释放")) {
                        SimCommand cmd; cmd.tick = st.pieSim->currentTick(); cmd.kind = SimCommandKind::CastAbilitySlot;
                        cmd.units = {target}; cmd.slotIndex = i; cmd.targetPos = v.pos;
                        st.pieSim->enqueueCommand(std::move(cmd));
                    }
                }
                if (ImGui::IsItemHovered()) {
                    DrawWowAbilityTooltip(ab, v, st.pieSim->objectDB(), st.renderer);
                }
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("背包/建造/录像")) {
            if (ImGui::SmallButton("建造农场")) st.piePendingBuildProto = "unit.base.farm";
            ImGui::SameLine();
            if (ImGui::SmallButton("建造兵营")) st.piePendingBuildProto = "unit.base.barracks";
            ImGui::SameLine();
            if (ImGui::SmallButton("建造冰霜塔")) st.piePendingBuildProto = "unit.custom.frost_tower";
            ImGui::SameLine();
            if (ImGui::SmallButton("保存录像(.wrep)")) {
                std::string err;
                if (ReplayFile::SaveToFile(st.replayPath, st.pieSim->recordedReplay(), st.project.name, &err))
                    st.statusBanner = "已保存录像至 " + st.replayPath.string();
            }
            ImGui::Text("确定性哈希: 0x%llx | 已录指令: %zu",
                        static_cast<unsigned long long>(st.pieSim->computeWorldHash()),
                        st.pieSim->recordedReplay().commands.size());
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("调试作弊(单人)")) {
            auto runCheat = [&](const std::string& cmdLine) {
                if (!st.pieSim) return;
                std::string fb;
                st.pieSim->tryExecuteCheatCommand(1, cmdLine, &fb);
                st.pieCheatFeedback = fb.empty() ? st.pieSim->lastCheatFeedback() : fb;
                st.audio.playSfx("sfx.click", 0.6f);
            };
            const auto& db = st.pieSim->objectDB();
            auto dispName = [&](const std::string& key, const std::string& fallback) -> std::string {
                if (key.empty()) return fallback;
                std::string s = db.stringTable().lookup(key);
                return (s.empty() || s == key) ? fallback : s;
            };
            auto matchFilter = [&](const std::string& idStr, const std::string& nameStr) -> bool {
                if (st.pieCheatFilter[0] == '\0') return true;
                std::string q(st.pieCheatFilter);
                std::transform(q.begin(), q.end(), q.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                std::string idL = idStr;
                std::transform(idL.begin(), idL.end(), idL.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                std::string nmL = nameStr;
                std::transform(nmL.begin(), nmL.end(), nmL.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return idL.find(q) != std::string::npos || nmL.find(q) != std::string::npos;
            };

            const bool allowed = st.pieSim->canExecuteCheats();
            ImGui::TextColored(allowed ? ImVec4(0.45f, 0.95f, 0.55f, 1.0f) : ImVec4(1.0f, 0.42f, 0.36f, 1.0f),
                               allowed ? "单人调试模式：秘籍已启用" : "当前模式已禁用秘籍（联机/回放模式禁止作弊）");
            if (!st.pieCheatFeedback.empty()) {
                ImGui::SameLine();
                ImGui::TextColored({1.0f, 0.88f, 0.45f, 1.0f}, "| %s", st.pieCheatFeedback.c_str());
            }

            // 1. 快捷调试按钮
            ImGui::BeginDisabled(!allowed);
            if (ImGui::SmallButton("+1万金木")) runCheat("greedisgood 10000");
            ImGui::SameLine(); if (ImGui::SmallButton("全阵营崇拜")) runCheat("-repmax all");
            ImGui::SameLine(); if (ImGui::SmallButton("满血满蓝")) runCheat("-heal");
            ImGui::SameLine(); if (ImGui::SmallButton("等级+5")) runCheat(std::format("-lvl {}", v.heroLevel + 5));
            ImGui::SameLine(); if (ImGui::SmallButton("+5技能/天赋点")) runCheat("-points 5 5");
            ImGui::SameLine(); if (ImGui::SmallButton("背包满级")) runCheat("-bagmax");
            ImGui::SameLine(); if (ImGui::SmallButton("免费修理")) runCheat("-repair");
            ImGui::SameLine(); if (ImGui::SmallButton("全坐骑")) runCheat("-mount all");
            ImGui::SameLine(); if (ImGui::SmallButton("全雕文")) runCheat("-glyph all");

            const bool godOn = st.pieSim->isCheatGodMode(1);
            const bool noCdOn = st.pieSim->isCheatNoCooldown(1);
            const bool revOn = st.pieSim->isCheatRevealMap();
            if (ImGui::SmallButton(godOn ? "无敌: 开" : "无敌: 关")) runCheat("-god");
            ImGui::SameLine();
            if (ImGui::SmallButton(noCdOn ? "零冷却: 开" : "零冷却: 关")) runCheat("-nocd");
            ImGui::SameLine();
            if (ImGui::SmallButton(revOn ? "去迷雾: 开" : "去迷雾: 关")) runCheat("-reveal");
            ImGui::SameLine();
            if (ImGui::SmallButton("当前职业套装(穿戴)")) runCheat("-equipset");

            ImGui::Separator();
            ImGui::SetNextItemWidth(220.0f);
            ImGui::InputTextWithHint("##CheatFilter", "筛选关键词 (套装/物品/阵营/坐骑/雕文/符文)", st.pieCheatFilter, sizeof(st.pieCheatFilter));
            ImGui::SameLine();
            if (ImGui::SmallButton("清空筛选")) st.pieCheatFilter[0] = '\0';

            // 2. 套装一键获取 / 穿戴
            {
                const auto& sets = db.sets();
                if (!sets.empty()) {
                    st.pieCheatSetIdx = std::clamp(st.pieCheatSetIdx, 0, static_cast<int>(sets.size()) - 1);
                    const auto& curSet = sets[static_cast<std::size_t>(st.pieCheatSetIdx)];
                    std::string curLabel = dispName(curSet.nameKey, curSet.idStr) + " (" + curSet.idStr + ")";
                    ImGui::SetNextItemWidth(260.0f);
                    if (ImGui::BeginCombo("套装##cheatSet", curLabel.c_str())) {
                        for (int i = 0; i < static_cast<int>(sets.size()); ++i) {
                            const auto& s = sets[static_cast<std::size_t>(i)];
                            const std::string nm = dispName(s.nameKey, s.idStr);
                            if (!matchFilter(s.idStr, nm)) continue;
                            std::string row = nm + " (" + s.idStr + ")";
                            if (ImGui::Selectable(row.c_str(), i == st.pieCheatSetIdx)) st.pieCheatSetIdx = i;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("整套入包")) runCheat("-set " + curSet.idStr);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("整套穿戴")) runCheat("-equipset " + curSet.idStr);
                }
            }

            // 3. 物品一键发放 / 直接装备
            {
                const auto& items = db.items();
                if (!items.empty()) {
                    st.pieCheatItemIdx = std::clamp(st.pieCheatItemIdx, 0, static_cast<int>(items.size()) - 1);
                    const auto& curIt = items[static_cast<std::size_t>(st.pieCheatItemIdx)];
                    std::string curLabel = dispName(curIt.nameKey, curIt.idStr) + " (" + curIt.idStr + ")";
                    ImGui::SetNextItemWidth(260.0f);
                    if (ImGui::BeginCombo("物品##cheatItem", curLabel.c_str())) {
                        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
                            const auto& it = items[static_cast<std::size_t>(i)];
                            const std::string nm = dispName(it.nameKey, it.idStr);
                            if (!matchFilter(it.idStr, nm)) continue;
                            std::string row = nm + " (" + it.idStr + ")";
                            if (ImGui::Selectable(row.c_str(), i == st.pieCheatItemIdx)) st.pieCheatItemIdx = i;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(68.0f);
                    ImGui::InputInt("##cheatItemCnt", &st.pieCheatItemCount, 1, 5);
                    st.pieCheatItemCount = std::clamp(st.pieCheatItemCount, 1, 20);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("发放物品")) runCheat(std::format("-item {} {}", curIt.idStr, st.pieCheatItemCount));
                    ImGui::SameLine();
                    if (ImGui::SmallButton("直接装备")) runCheat("-equip " + curIt.idStr);
                }
            }

            // 4. 阵营声望调整
            {
                const auto& factions = db.factions();
                if (!factions.empty()) {
                    st.pieCheatFactionIdx = std::clamp(st.pieCheatFactionIdx, 0, static_cast<int>(factions.size()) - 1);
                    const auto& curFac = factions[static_cast<std::size_t>(st.pieCheatFactionIdx)];
                    const int32_t curRepVal = st.pieSim->getReputation(1, curFac.idStr);
                    std::string curLabel = std::format("{} ({})", dispName(curFac.nameKey, curFac.idStr), curRepVal);
                    ImGui::SetNextItemWidth(260.0f);
                    if (ImGui::BeginCombo("声望##cheatFac", curLabel.c_str())) {
                        for (int i = 0; i < static_cast<int>(factions.size()); ++i) {
                            const auto& f = factions[static_cast<std::size_t>(i)];
                            const std::string nm = dispName(f.nameKey, f.idStr);
                            if (!matchFilter(f.idStr, nm)) continue;
                            std::string row = std::format("{} ({}) [{}]", nm, st.pieSim->getReputation(1, f.idStr), f.idStr);
                            if (ImGui::Selectable(row.c_str(), i == st.pieCheatFactionIdx)) st.pieCheatFactionIdx = i;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(86.0f);
                    ImGui::InputInt("##cheatRepAmt", &st.pieCheatRepDelta, 1000, 5000);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("加声望")) runCheat(std::format("-rep {} {}", curFac.idStr, st.pieCheatRepDelta));
                    ImGui::SameLine();
                    if (ImGui::SmallButton("设为崇拜")) runCheat("-repmax " + curFac.idStr);
                }
            }

            // 5. 坐骑 / 雕文 / 符文快速调试
            {
                const auto& mounts = db.mounts();
                if (!mounts.empty()) {
                    st.pieCheatMountIdx = std::clamp(st.pieCheatMountIdx, 0, static_cast<int>(mounts.size()) - 1);
                    const auto& curM = mounts[static_cast<std::size_t>(st.pieCheatMountIdx)];
                    ImGui::SetNextItemWidth(170.0f);
                    if (ImGui::BeginCombo("坐骑##cheatMount", dispName(curM.nameKey, curM.idStr).c_str())) {
                        for (int i = 0; i < static_cast<int>(mounts.size()); ++i) {
                            const auto& m = mounts[static_cast<std::size_t>(i)];
                            const std::string nm = dispName(m.nameKey, m.idStr);
                            if (!matchFilter(m.idStr, nm)) continue;
                            if (ImGui::Selectable((nm + "##m" + std::to_string(i)).c_str(), i == st.pieCheatMountIdx)) st.pieCheatMountIdx = i;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("解锁坐骑")) runCheat("-mount " + curM.idStr);
                }
                const auto& glyphs = db.glyphs();
                if (!glyphs.empty()) {
                    ImGui::SameLine();
                    st.pieCheatGlyphIdx = std::clamp(st.pieCheatGlyphIdx, 0, static_cast<int>(glyphs.size()) - 1);
                    const auto& curG = glyphs[static_cast<std::size_t>(st.pieCheatGlyphIdx)];
                    ImGui::SetNextItemWidth(170.0f);
                    if (ImGui::BeginCombo("雕文##cheatGlyph", dispName(curG.nameKey, curG.idStr).c_str())) {
                        for (int i = 0; i < static_cast<int>(glyphs.size()); ++i) {
                            const auto& g = glyphs[static_cast<std::size_t>(i)];
                            const std::string nm = dispName(g.nameKey, g.idStr);
                            if (!matchFilter(g.idStr, nm)) continue;
                            if (ImGui::Selectable((nm + "##g" + std::to_string(i)).c_str(), i == st.pieCheatGlyphIdx)) st.pieCheatGlyphIdx = i;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("习得雕文")) runCheat("-glyph " + curG.idStr);
                }
            }
            {
                const auto& runes = db.runes();
                if (!runes.empty()) {
                    st.pieCheatRuneIdx = std::clamp(st.pieCheatRuneIdx, 0, static_cast<int>(runes.size()) - 1);
                    const auto& curR = runes[static_cast<std::size_t>(st.pieCheatRuneIdx)];
                    ImGui::SetNextItemWidth(200.0f);
                    if (ImGui::BeginCombo("符文##cheatRune", dispName(curR.nameKey, curR.idStr).c_str())) {
                        for (int i = 0; i < static_cast<int>(runes.size()); ++i) {
                            const auto& r = runes[static_cast<std::size_t>(i)];
                            const std::string nm = dispName(r.nameKey, r.idStr);
                            if (!matchFilter(r.idStr, nm)) continue;
                            if (ImGui::Selectable((nm + "##r" + std::to_string(i)).c_str(), i == st.pieCheatRuneIdx)) st.pieCheatRuneIdx = i;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    static const char* kSlotNames[] = {"自动选孔", "主手(0)", "副手(1)", "头部(2)", "胸甲(3)", "腿部(4)", "脚部(5)", "手部(6)", "饰品(7)", "项链(8)", "指环1(9)", "指环2(10)", "肩部(11)"};
                    ImGui::SetNextItemWidth(100.0f);
                    ImGui::Combo("##cheatRuneSlot", &st.pieCheatRuneSlot, kSlotNames, 13);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("镶嵌符文")) {
                        if (st.pieCheatRuneSlot <= 0) runCheat("-rune " + curR.idStr);
                        else runCheat(std::format("-rune {} {}", curR.idStr, st.pieCheatRuneSlot - 1));
                    }
                }
            }

            // 6. 命令行直接输入
            ImGui::Separator();
            ImGui::SetNextItemWidth(-70.0f);
            bool submitCmd = ImGui::InputTextWithHint("##PieCheatCmd", "输入 Cheat 指令，如 -gold 50000 / -equipset archmage / -repmax all / -cheat",
                                                      st.pieCheatCmdBuf, sizeof(st.pieCheatCmdBuf), ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            if (ImGui::SmallButton("执行##cheatExec") || submitCmd) {
                std::string line = st.pieCheatCmdBuf;
                st.pieCheatCmdBuf[0] = '\0';
                if (!line.empty()) runCheat(line);
            }
            ImGui::EndDisabled();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();

    // Shared WoW-style PIE floating viewers ([C] Paperdoll, [I] Bag, [T] Talent Tree, [K] Spellbook)
    if (v.isHero) {
        if (st.pieShowCharSheet) {
            DrawWowCharacterSheetWindow(&st.pieShowCharSheet, st.pieCharSheetState, v, target,
                                        *st.pieSim, st.renderer, st.audio, st.renderOpts.useHdArt, st.pieUiAnimTimeSec);
        }
        if (st.pieShowBag) {
            DrawWowBagWindow(&st.pieShowBag, st.pieBagState, v, target,
                             *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
        }
        if (st.pieShowTalentTree) {
            DrawWowTalentTreeWindow(&st.pieShowTalentTree, st.pieTalentState, v, target,
                                    *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
        }
        if (st.pieShowSpellbook) {
            DrawWowSpellbookWindow(&st.pieShowSpellbook, st.pieSpellbookState, v, target, st.piePendingCastSlot,
                                   *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
        }
    }
    if (st.pieShowShop) {
        const UnitInspectorView* heroPtr = v.isHero ? &v : nullptr;
        DrawWowShopWindow(&st.pieShowShop, st.pieShopState, heroPtr, heroPtr ? target : kInvalidEntity,
                          *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
    }
    if (st.pieShowEnchanter) {
        const UnitInspectorView* heroPtr = v.isHero ? &v : nullptr;
        DrawWowEnchanterWindow(&st.pieShowEnchanter, st.pieEnchanterState, heroPtr, heroPtr ? target : kInvalidEntity,
                               *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
    }
    if (st.pieShowQuestLog) {
        const UnitInspectorView* heroPtr = v.isHero ? &v : nullptr;
        DrawWowQuestLogWindow(&st.pieShowQuestLog, st.pieQuestLogState, heroPtr,
                              *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
    }
    if (st.pieShowDungeon) {
        const UnitInspectorView* heroPtr = v.isHero ? &v : nullptr;
        DrawWowDungeonFinderWindow(&st.pieShowDungeon, st.pieDungeonState, heroPtr, heroPtr ? target : kInvalidEntity,
                                   *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
    }
    {
        EntityHandle pieHero = st.pieSim->getMainHero(1);
        if (!pieHero.valid() && v.isHero) pieHero = target;
        EntityHandle pieLocked = kInvalidEntity;
        if (st.pieShowPvp) {
            DrawWowPvpWindow(&st.pieShowPvp, st.piePvpState, 1, pieHero, pieLocked,
                             *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
        }
        const ImVec2 vpSz = ImGui::GetMainViewport()->Size;
        DrawWowPvpMatchHud(1, pieHero, &pieLocked, *st.pieSim, st.renderer, st.audio,
                           st.pieUiAnimTimeSec, vpSz.x, vpSz.y);
        if (pieLocked.valid() && pieHero.valid() && pieLocked != pieHero) {
            st.pieSim->orderAttackUnit(pieHero, pieLocked);
        }
    }
    if (st.pieShowRts) {
        DrawWowRtsCommandWindow(&st.pieShowRts, st.pieRtsState, st.piePendingBuildProto,
                                *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
    }
    // v37: 声望 / 坐骑收藏 / 雕文与符文
    if (st.pieShowReputation) {
        DrawWowReputationWindow(&st.pieShowReputation, st.pieProgressionState, *st.pieSim, st.renderer, st.audio,
                                st.pieUiAnimTimeSec);
    }
    if (st.pieShowMount) {
        DrawWowMountCollectionWindow(&st.pieShowMount, st.pieProgressionState, v.isHero ? target : kInvalidEntity,
                                     *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
    }
    if (st.pieShowGlyph) {
        DrawWowGlyphRuneWindow(&st.pieShowGlyph, st.pieProgressionState, v.isHero ? target : kInvalidEntity,
                               *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
    }
    DrawWowDialogueWindow(st.pieDialogueState, *st.pieSim, st.renderer, st.audio, st.pieUiAnimTimeSec);
}

void DrawDebuggerAndConsoleWindow(EditorState& st) {
    if (!ImGui::Begin(kWinDebugger)) {
        ImGui::End();
        return;
    }

    int errCnt = 0, warnCnt = 0;
    for (const auto& is : st.validationIssues) {
        if (is.severity == ValidationSeverity::Error) ++errCnt;
        else if (is.severity == ValidationSeverity::Warning) ++warnCnt;
    }

    if (ImGui::BeginTabBar("DebuggerTabs")) {
        auto tabFlags = [&](int idx) -> ImGuiTabItemFlags {
            if (st.requestedDebuggerTab == idx) {
                st.requestedDebuggerTab = -1;
                return ImGuiTabItemFlags_SetSelected;
            }
            return 0;
        };

        // Tab 0: Lua Debugger & Console
        if (ImGui::BeginTabItem("调试与控制台", nullptr, tabFlags(0))) {
            if (st.pieSim) {
                auto& vm = st.pieSim->scriptVM();
                ImGui::Text("帧:%llu | 单位:%zu | 积分:%d | 碰撞:%u | Lua内存:%.1f/%.0fKB | 协程:%zu",
                            static_cast<unsigned long long>(st.pieSim->currentTick()),
                            st.pieSim->aliveUnitCount(), st.pieSim->getScore(1),
                            st.pieSim->lastTickCollisionCount(),
                            vm.memoryUsedBytes() / 1024.0, vm.memoryLimitBytes() / 1024.0, vm.activeCoroutineCount());
                if (vm.isPaused() && vm.pauseInfo()) {
                    const auto& pi = *vm.pauseInfo();
                    ImGui::TextColored({1.0f, 0.85f, 0.2f, 1.0f}, "断点暂停 -> %s:%d (触发器:%s #%u)",
                                       pi.sourceFile.c_str(), pi.luaLine, pi.triggerId.c_str(), pi.astNodeId);
                    if (ImGui::SmallButton("继续(F5)")) vm.debuggerContinue();
                    ImGui::SameLine(); if (ImGui::SmallButton("步过")) vm.debuggerStepOver();
                    ImGui::SameLine(); if (ImGui::SmallButton("步入")) vm.debuggerStepInto();
                    ImGui::SameLine(); if (ImGui::SmallButton("跳出")) vm.debuggerStepOut();
                }
            }
            static const char* kLvls[] = {"全部日志", "警告+错误", "仅错误"};
            ImGui::SetNextItemWidth(110);
            ImGui::Combo("##LogLvl", &st.consoleLevelFilter, kLvls, 3);
            ImGui::SameLine();
            if (ImGui::SmallButton("立即校验")) st.runValidation();
            ImGui::Separator();

            const float cmdBarH = st.pieSim ? 32.0f : 0.0f;
            ImGui::BeginChild("ConsoleScroll", ImVec2(0, -cmdBarH), true);
            for (const auto& e : Logger::Instance().snapshot()) {
                if (st.consoleLevelFilter == 1 && e.level == LogLevel::Info) continue;
                if (st.consoleLevelFilter == 2 && e.level != LogLevel::Error) continue;
                ImVec4 col = (e.level == LogLevel::Error) ? ImVec4(1.0f, 0.35f, 0.35f, 1.0f)
                           : (e.level == LogLevel::Warn)  ? ImVec4(1.0f, 0.85f, 0.3f, 1.0f)
                                                          : ImVec4(0.85f, 0.9f, 0.95f, 1.0f);
                ImGui::TextColored(col, "[%s] %s", e.category.c_str(), e.message.c_str());
            }
            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
            ImGui::EndChild();
            if (st.pieSim) {
                ImGui::SetNextItemWidth(-70.0f);
                bool enterExec = ImGui::InputTextWithHint("##ConsoleCheat", "单人 PIE 调试指令 (-gold / -repmax / -item / -equipset / -god / -cheat)",
                                                          st.pieCheatCmdBuf, sizeof(st.pieCheatCmdBuf), ImGuiInputTextFlags_EnterReturnsTrue);
                ImGui::SameLine();
                if (ImGui::SmallButton("执行##conCheat") || enterExec) {
                    std::string line = st.pieCheatCmdBuf;
                    st.pieCheatCmdBuf[0] = '\0';
                    if (!line.empty()) {
                        st.pieSim->submitPlayerChat(1, line);
                        st.pieCheatFeedback = st.pieSim->lastCheatFeedback();
                    }
                }
            }
            ImGui::EndTabItem();
        }

        // Tab 1: Map Validation Panel
        std::string valTabName = std::format("地图校验 ({}错/{}警)###ValTab", errCnt, warnCnt);
        if (ImGui::BeginTabItem(valTabName.c_str(), nullptr, tabFlags(1))) {
            if (ImGui::SmallButton("重新执行全图校验")) st.runValidation();
            ImGui::SameLine();
            if (ImGui::SmallButton("全部")) st.validationFilterSeverity = -1;
            ImGui::SameLine();
            if (ImGui::SmallButton("仅错误")) st.validationFilterSeverity = 2;
            ImGui::SameLine();
            if (ImGui::SmallButton("仅警告")) st.validationFilterSeverity = 1;
            ImGui::SameLine();
            if (ImGui::SmallButton("导出报告##valexport")) {
                const auto outP = st.projectDir / "validation_report.txt";
                std::ofstream ofs(outP, std::ios::binary);
                if (ofs) {
                    for (const auto& is : st.validationIssues) {
                        const char* sev = is.severity == ValidationSeverity::Error ? "ERROR"
                                        : is.severity == ValidationSeverity::Warning ? "WARN" : "INFO";
                        ofs << "[" << sev << "] [" << is.category << "] " << is.message;
                        if (!is.targetId.empty()) ofs << " (target=" << is.targetId << ")";
                        ofs << "\n";
                    }
                    st.statusBanner = "已导出校验报告至 " + outP.string();
                }
            }
            {
                std::set<std::string> cats;
                for (const auto& is : st.validationIssues) cats.insert(is.category);
                ImGui::SetNextItemWidth(150);
                const std::string catPreview = st.validationFilterCategory.empty() ? "全部类别" : st.validationFilterCategory;
                if (ImGui::BeginCombo("类别过滤##valcat", catPreview.c_str())) {
                    if (ImGui::Selectable("全部类别", st.validationFilterCategory.empty())) st.validationFilterCategory.clear();
                    for (const auto& c : cats) {
                        if (ImGui::Selectable(c.c_str(), c == st.validationFilterCategory)) st.validationFilterCategory = c;
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(200);
                ImGui::InputTextWithHint("##valsearch", "搜索问题描述/目标...", st.validationSearchBuf, sizeof(st.validationSearchBuf));
            }
            ImGui::Separator();

            if (st.validationIssues.empty()) {
                ImGui::TextColored({0.35f, 0.95f, 0.50f, 1.0f}, "校验通过！未发现悬空原型、越界对象、断裂引用或脚本语法错误。");
            } else if (ImGui::BeginTable("ValTable", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
                ImGui::TableSetupColumn("级别", ImGuiTableColumnFlags_WidthFixed, 56.0f);
                ImGui::TableSetupColumn("类别", ImGuiTableColumnFlags_WidthFixed, 76.0f);
                ImGui::TableSetupColumn("问题描述");
                ImGui::TableSetupColumn("定位", ImGuiTableColumnFlags_WidthFixed, 66.0f);
                ImGui::TableHeadersRow();

                for (int i = 0; i < static_cast<int>(st.validationIssues.size()); ++i) {
                    const auto& is = st.validationIssues[static_cast<std::size_t>(i)];
                    if (st.validationFilterSeverity >= 0 && static_cast<int>(is.severity) != st.validationFilterSeverity) continue;
                    if (!st.validationFilterCategory.empty() && is.category != st.validationFilterCategory) continue;
                    if (st.validationSearchBuf[0] != '\0' &&
                        !ContainsCaseInsensitive(is.message, st.validationSearchBuf) &&
                        !ContainsCaseInsensitive(is.category, st.validationSearchBuf) &&
                        !ContainsCaseInsensitive(is.targetId, st.validationSearchBuf)) continue;
                    ImGui::TableNextRow();
                    ImGui::PushID(i);
                    ImGui::TableSetColumnIndex(0);
                    if (is.severity == ValidationSeverity::Error) ImGui::TextColored({1.0f, 0.35f, 0.35f, 1.0f}, "错误");
                    else if (is.severity == ValidationSeverity::Warning) ImGui::TextColored({1.0f, 0.85f, 0.3f, 1.0f}, "警告");
                    else ImGui::TextColored({0.55f, 0.85f, 1.0f, 1.0f}, "提示");

                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(is.category.c_str());

                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextWrapped("%s", is.message.c_str());

                    ImGui::TableSetColumnIndex(3);
                    if (ImGui::SmallButton("定位")) st.jumpToValidationIssue(is);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }

        // Tab 2: Operation History Panel (Undo/Redo Stack Visual Jumper)
        std::string histTabName = std::format("操作历史 ({}/{})###HistTab", st.cmdStack.undoCount(), st.cmdStack.undoCount() + st.cmdStack.redoCount());
        if (ImGui::BeginTabItem(histTabName.c_str(), nullptr, tabFlags(2))) {
            ImGui::BeginDisabled(!st.cmdStack.canUndo());
            if (ImGui::SmallButton("撤销 (Ctrl+Z)")) { st.cmdStack.undo(); }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!st.cmdStack.canRedo());
            if (ImGui::SmallButton("重做 (Ctrl+Y)")) { st.cmdStack.redo(); }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton("清空历史")) st.cmdStack.clear();
            ImGui::Separator();

            ImGui::BeginChild("HistScroll", ImVec2(0, 0), true);
            auto undos = st.cmdStack.undoLabels();
            auto redos = st.cmdStack.redoLabels();
            if (ImGui::Selectable("[0] 初始状态", undos.empty())) {
                st.cmdStack.jumpToUndoDepth(0);
            }
            for (std::size_t i = 0; i < undos.size(); ++i) {
                bool isCurrent = (i + 1 == undos.size());
                std::string lbl = std::format("[{}] {}{}", i + 1, undos[i], isCurrent ? "  ◀ 当前" : "");
                if (ImGui::Selectable(lbl.c_str(), isCurrent)) {
                    st.cmdStack.jumpToUndoDepth(i + 1);
                }
            }
            for (std::size_t i = 0; i < redos.size(); ++i) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.58f, 0.65f, 1.0f));
                std::string lbl = std::format("[{}] (已撤销) {}", undos.size() + i + 1, redos[i]);
                if (ImGui::Selectable(lbl.c_str(), false)) {
                    st.cmdStack.jumpToUndoDepth(undos.size() + i + 1);
                }
                ImGui::PopStyleColor();
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        // Tab 3: Performance & Scene Telemetry Panel
        if (ImGui::BeginTabItem("性能与场景统计", nullptr, tabFlags(3))) {
            ImGuiIO& io = ImGui::GetIO();
            auto fs = st.renderer.lastFrameStats();
            ImGui::Columns(2, "PerfCols", true);
            ImGui::TextColored({0.45f, 0.95f, 0.55f, 1.0f}, "帧率: %.1f FPS  (%.2f ms)", io.Framerate, st.lastFrameMs);
            ImGui::Text("Draw Calls: %u  |  蒙皮绘制: %u  |  三角形数: %u", fs.drawCalls, fs.skinnedDraws, fs.triangles);
            ImGui::PlotLines("FPS 曲线", st.fpsHistory.data(), static_cast<int>(st.fpsHistory.size()),
                             st.fpsHistoryOffset, nullptr, 0.0f, 144.0f, ImVec2(-1, 68));
            ImGui::NextColumn();
            ImGui::Text("地图尺寸: %d x %d (%d 格)", st.project.terrain.width(), st.project.terrain.height(),
                        st.project.terrain.width() * st.project.terrain.height());
            ImGui::Text("摆放单位: %zu  |  装饰物: %zu  |  区域: %zu",
                        st.project.terrain.unitPlacements().size(),
                        st.project.terrain.doodads().size(),
                        st.project.terrain.regions().size());
            ImGui::Text("镜头预设: %zu  |  触发器: %zu  |  任务: %zu",
                        st.project.terrain.cameraPresets().size(),
                        st.project.triggers.triggers.size(),
                        st.project.quests.size());
            ImGui::Checkbox("在视口右上角显示性能 HUD", &st.showViewportPerfHud);
            ImGui::Columns(1);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void DrawObjectManagerWindow(EditorState& st) {
    if (!ImGui::Begin(kWinObjectManager)) {
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##ObjMgrSearch", "搜索场景对象 (原型 / 名称 / ID)...", st.objManagerSearchBuf, sizeof(st.objManagerSearchBuf));
    const char* q = st.objManagerSearchBuf;
    if (ImGui::BeginTabBar("ObjMgrTabs")) {
        // 1. Placed units
        if (ImGui::BeginTabItem(std::format("单位 ({})", st.project.terrain.unitPlacements().size()).c_str())) {
            if (!st.selectedUnits.empty()) {
                ImGui::TextColored({0.45f, 0.92f, 1.0f, 1.0f}, "已选 %zu 个单位", st.selectedUnits.size());
                ImGui::SameLine();
                if (ImGui::SmallButton("全选单位")) {
                    st.selectedUnits.clear();
                    for (int i = 0; i < static_cast<int>(st.project.terrain.unitPlacements().size()); ++i) st.selectedUnits.insert(i);
                    st.selectedPlacedUnitIdx = st.selectedUnits.empty() ? -1 : *st.selectedUnits.begin();
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("删除选中单位")) st.deleteSelection();
            }
            if (ImGui::BeginChild("ObjMgrUnits")) {
                auto& units = st.project.terrain.unitPlacements();
                int pendingDelete = -1;
                for (int i = 0; i < static_cast<int>(units.size()); ++i) {
                    auto& u = units[static_cast<std::size_t>(i)];
                    if (!ContainsCaseInsensitive(u.protoId, q)) continue;
                    ImGui::PushID(i);
                    std::string lbl = std::format("{} [队伍{}] ({:.1f},{:.1f})", u.protoId, u.owner, u.x, u.y);
                    if (ImGui::Selectable(lbl.c_str(), st.selectedPlacedUnitIdx == i)) {
                        if (ImGui::GetIO().KeyCtrl) {
                            if (st.selectedUnits.count(i)) st.selectedUnits.erase(i);
                            else st.selectedUnits.insert(i);
                            st.selectedPlacedUnitIdx = st.selectedUnits.empty() ? -1
                                : (st.selectedUnits.count(i) ? i : *st.selectedUnits.begin());
                            st.selectedDoodadIdx = st.selectedDoodads.empty() ? -1 : *st.selectedDoodads.begin();
                            st.selectedInteractableIdx = st.selectedInteractables.empty() ? -1 : *st.selectedInteractables.begin();
                        } else {
                            st.selectSingleUnit(i);
                        }
                        st.focusCameraOnWorld({u.x, u.y});
                    }
                    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        st.showSelectionInspector = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删")) pendingDelete = i;
                    ImGui::PopID();
                }
                if (pendingDelete >= 0) {
                    st.selectSingleUnit(pendingDelete);
                    st.deleteSelection();
                }
            }
            ImGui::EndChild();
            if (!st.selectedUnits.empty() && ImGui::CollapsingHeader("批量编辑选中单位", ImGuiTreeNodeFlags_DefaultOpen)) {
                static int bOwner = 1, bLevel = 1;
                static float bFacing = 0.0f, bRespawn = 0.0f, bScale = 0.0f, bRadius = 0.0f;
                static char bTeamColor[32] = "";
                static char bDialogue[128] = "";
                static char bQuest[128] = "";
                static char bAiScript[128] = "";
                static bool bClearText = false;
                static bool bOwnerE = false, bLevelE = false, bFacingE = false, bRespawnE = false, bScaleE = false, bRadiusE = false;
                ImGui::Checkbox("改阵营##unit", &bOwnerE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::SliderInt("阵营##unit", &bOwner, 0, 7);
                ImGui::SameLine();
                ImGui::Checkbox("改等级##unit", &bLevelE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::SliderInt("等级##unit", &bLevel, 1, 100);
                ImGui::Checkbox("改朝向##unit", &bFacingE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("朝向##unit", &bFacing, 1.0f, -180.0f, 180.0f, "%.0f°");
                ImGui::Checkbox("改重生##unit", &bRespawnE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("重生##unit", &bRespawn, 1.0f, 0.0f, 600.0f, "%.0fs");
                ImGui::SameLine();
                ImGui::Checkbox("改缩放##unit", &bScaleE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("缩放##unit", &bScale, 0.02f, 0.0f, 5.0f, "%.2f");
                ImGui::SameLine();
                ImGui::Checkbox("改碰撞##unit", &bRadiusE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("碰撞##unit", &bRadius, 0.02f, 0.0f, 5.0f, "%.2f");
                ImGui::SetNextItemWidth(150); ImGui::InputTextWithHint("队伍色##unit", "留空=不修改 / team", bTeamColor, sizeof(bTeamColor));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(180); ImGui::InputTextWithHint("对话##unit", "留空=不修改 dialogueId", bDialogue, sizeof(bDialogue));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(180); ImGui::InputTextWithHint("任务##unit", "留空=不修改 questGiverId", bQuest, sizeof(bQuest));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(180); ImGui::InputTextWithHint("AI脚本##unit", "留空=不修改 aiScript", bAiScript, sizeof(bAiScript));
                ImGui::SameLine();
                ImGui::Checkbox("空文本=清空##unit", &bClearText);
                ImGui::SameLine();
                if (ImGui::SmallButton("应用到选中##unit")) {
                    auto before = st.project.terrain.unitPlacements();
                    auto after = before;
                    for (int idx : st.selectedUnits) {
                        if (idx < 0 || idx >= static_cast<int>(after.size())) continue;
                        auto& e = after[static_cast<std::size_t>(idx)];
                        if (bOwnerE) e.owner = std::clamp(bOwner, 0, 7);
                        if (bLevelE) e.startLevel = std::clamp(bLevel, 1, 100);
                        if (bFacingE) e.facing = bFacing * kDegToRadAux;
                        if (bRespawnE) e.respawnSec = std::max(0.0f, bRespawn);
                        if (bScaleE) e.scale = std::max(0.0f, bScale);
                        if (bRadiusE) e.collisionRadius = std::max(0.0f, bRadius);
                        if (bClearText || bTeamColor[0]) e.teamColorHex = bTeamColor;
                        if (bClearText || bDialogue[0]) e.dialogueId = bDialogue;
                        if (bClearText || bQuest[0]) e.questGiverId = bQuest;
                        if (bClearText || bAiScript[0]) e.aiScript = bAiScript;
                    }
                    if (!bOwnerE && !bLevelE && !bFacingE && !bRespawnE && !bScaleE && !bRadiusE &&
                        !bClearText && !bTeamColor[0] && !bDialogue[0] && !bQuest[0] && !bAiScript[0]) {
                        st.statusBanner = "未勾选任何参与修改的字段";
                    } else {
                        PushVectorEdit(st, std::format("批量修改 {} 个单位", st.selectedUnits.size()),
                                       &st.project.terrain.unitPlacements(), before);
                    }
                }
            }
            ImGui::EndTabItem();
        }
        // 2. Doodads
        if (ImGui::BeginTabItem(std::format("装饰物 ({})", st.project.terrain.doodads().size()).c_str())) {
            if (!st.selectedDoodads.empty()) {
                ImGui::TextColored({0.45f, 0.92f, 1.0f, 1.0f}, "已选 %zu 个装饰物", st.selectedDoodads.size());
                ImGui::SameLine();
                if (ImGui::SmallButton("全选装饰物")) {
                    st.selectedDoodads.clear();
                    for (int i = 0; i < static_cast<int>(st.project.terrain.doodads().size()); ++i) st.selectedDoodads.insert(i);
                    st.selectedDoodadIdx = st.selectedDoodads.empty() ? -1 : *st.selectedDoodads.begin();
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("删除选中装饰物")) st.deleteSelection();
            }
            if (ImGui::BeginChild("ObjMgrDoodads")) {
                auto& doods = st.project.terrain.doodads();
                int pendingDelete = -1;
                for (int i = 0; i < static_cast<int>(doods.size()); ++i) {
                    auto& d = doods[static_cast<std::size_t>(i)];
                    if (!ContainsCaseInsensitive(d.kind, q)) continue;
                    ImGui::PushID(i);
                    std::string lbl = std::format("{} ({:.1f},{:.1f}) x{:.2f}", d.kind, d.x, d.y, d.scale);
                    if (ImGui::Selectable(lbl.c_str(), st.selectedDoodadIdx == i)) {
                        if (ImGui::GetIO().KeyCtrl) {
                            if (st.selectedDoodads.count(i)) st.selectedDoodads.erase(i);
                            else st.selectedDoodads.insert(i);
                            st.selectedDoodadIdx = st.selectedDoodads.empty() ? -1
                                : (st.selectedDoodads.count(i) ? i : *st.selectedDoodads.begin());
                            st.selectedPlacedUnitIdx = st.selectedUnits.empty() ? -1 : *st.selectedUnits.begin();
                            st.selectedInteractableIdx = st.selectedInteractables.empty() ? -1 : *st.selectedInteractables.begin();
                        } else {
                            st.selectSingleDoodad(i);
                        }
                        st.focusCameraOnWorld({d.x, d.y});
                    }
                    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        st.showSelectionInspector = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删")) pendingDelete = i;
                    ImGui::PopID();
                }
                if (pendingDelete >= 0) {
                    st.selectSingleDoodad(pendingDelete);
                    st.deleteSelection();
                }
            }
            ImGui::EndChild();
            if (!st.selectedDoodads.empty() && ImGui::CollapsingHeader("批量编辑选中装饰物", ImGuiTreeNodeFlags_DefaultOpen)) {
                static float bdScale = 1.0f, bdYaw = 0.0f, bdRadius = 0.32f;
                static bool bdBlocks = true, bdWalkTop = false, bdShadow = true;
                static bool bdScaleE = false, bdYawE = false, bdRadiusE = false, bdBlocksE = false, bdWalkTopE = false, bdShadowE = false;
                ImGui::Checkbox("改缩放##dood", &bdScaleE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("缩放##dood", &bdScale, 0.02f, 0.05f, 5.0f, "%.2f");
                ImGui::SameLine();
                ImGui::Checkbox("改朝向##dood", &bdYawE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("朝向##dood", &bdYaw, 1.0f, -180.0f, 180.0f, "%.0f°");
                ImGui::SameLine();
                ImGui::Checkbox("改碰撞##dood", &bdRadiusE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("碰撞##dood", &bdRadius, 0.01f, 0.0f, 3.0f, "%.2f");
                ImGui::Checkbox("改阻挡##dood", &bdBlocksE); ImGui::SameLine(); ImGui::Checkbox("阻挡寻路##dood", &bdBlocks);
                ImGui::SameLine(); ImGui::Checkbox("改顶面##dood", &bdWalkTopE); ImGui::SameLine(); ImGui::Checkbox("可站立顶面##dood", &bdWalkTop);
                ImGui::SameLine(); ImGui::Checkbox("改阴影##dood", &bdShadowE); ImGui::SameLine(); ImGui::Checkbox("投射阴影##dood", &bdShadow);
                ImGui::SameLine();
                if (ImGui::SmallButton("应用到选中##dood")) {
                    auto before = st.project.terrain.doodads();
                    auto after = before;
                    for (int idx : st.selectedDoodads) {
                        if (idx < 0 || idx >= static_cast<int>(after.size())) continue;
                        auto& e = after[static_cast<std::size_t>(idx)];
                        if (bdScaleE) e.scale = std::max(0.05f, bdScale);
                        if (bdYawE) e.yaw = bdYaw * kDegToRadAux;
                        if (bdRadiusE) e.collisionRadius = std::max(0.0f, bdRadius);
                        if (bdBlocksE) e.blocksPath = bdBlocks;
                        if (bdWalkTopE) e.walkableTop = bdWalkTop;
                        if (bdShadowE) e.castsShadow = bdShadow;
                    }
                    if (bdScaleE || bdYawE || bdRadiusE || bdBlocksE || bdWalkTopE || bdShadowE) {
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            std::format("批量修改 {} 个装饰物", st.selectedDoodads.size()),
                            [&st, after]() {
                                st.project.terrain.doodads() = after;
                                st.project.terrain.rebuildWalkabilityFromCliffs();
                                st.projectDirty = true;
                            },
                            [&st, before]() {
                                st.project.terrain.doodads() = before;
                                st.project.terrain.rebuildWalkabilityFromCliffs();
                                st.projectDirty = true;
                            }));
                    } else {
                        st.statusBanner = "未勾选任何参与修改的字段";
                    }
                }
            }
            ImGui::EndTabItem();
        }
        // 3. Interactables / destructibles
        if (ImGui::BeginTabItem(std::format("可破坏物/交互物 ({})", st.project.interactables.size()).c_str())) {
            // Drop stale picks that no longer address an interactable in the current project.
            for (auto it = st.objMgrInteractablePicks.begin(); it != st.objMgrInteractablePicks.end();) {
                if (*it < 0 || *it >= static_cast<int>(st.project.interactables.size())) it = st.objMgrInteractablePicks.erase(it);
                else ++it;
            }
            if (!st.objMgrInteractablePicks.empty()) {
                ImGui::TextColored({0.45f, 0.92f, 1.0f, 1.0f}, "已勾选 %zu 个交互物", st.objMgrInteractablePicks.size());
                ImGui::SameLine();
                if (ImGui::SmallButton("全选交互物")) {
                    st.objMgrInteractablePicks.clear();
                    for (int i = 0; i < static_cast<int>(st.project.interactables.size()); ++i) st.objMgrInteractablePicks.insert(i);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("清空勾选##inter")) st.objMgrInteractablePicks.clear();
                ImGui::SameLine();
                if (ImGui::SmallButton("删除勾选##inter")) {
                    auto picks = st.objMgrInteractablePicks;
                    st.requestConfirm("删除勾选的交互物", std::format("确定删除 {} 个交互物/可破坏物？该操作可撤销。", picks.size()), [&st, picks]() {
                        auto before = st.project.interactables;
                        auto after = before;
                        for (auto rit = picks.rbegin(); rit != picks.rend(); ++rit) {
                            if (*rit >= 0 && *rit < static_cast<int>(after.size())) after.erase(after.begin() + *rit);
                        }
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            std::format("批量删除 {} 个交互物", picks.size()),
                            [&st, after]() { st.project.interactables = after; st.selectedInteractableIdx = -1; st.selectedInteractables.clear(); st.projectDirty = true; },
                            [&st, before]() { st.project.interactables = before; st.selectedInteractableIdx = -1; st.selectedInteractables.clear(); st.projectDirty = true; }
                        ));
                        st.objMgrInteractablePicks.clear();
                    });
                }
            }
            if (ImGui::BeginChild("ObjMgrInteractables")) {
                int pendingDelete = -1;
                for (int i = 0; i < static_cast<int>(st.project.interactables.size()); ++i) {
                    auto& it = st.project.interactables[static_cast<std::size_t>(i)];
                    if (!ContainsCaseInsensitive(it.name, q) && !ContainsCaseInsensitive(it.id, q)) continue;
                    ImGui::PushID(i);
                    bool picked = st.objMgrInteractablePicks.count(i) != 0;
                    if (ImGui::Checkbox("##pick", &picked)) {
                        if (picked) st.objMgrInteractablePicks.insert(i);
                        else st.objMgrInteractablePicks.erase(i);
                    }
                    ImGui::SameLine();
                    std::string lbl = std::format("{} ({}) [{:.1f},{:.1f}]", it.name, it.id, it.pos.x, it.pos.y);
                    if (ImGui::Selectable(lbl.c_str(), st.selectedInteractableIdx == i)) {
                        st.selectSingleInteractable(i);
                        st.focusCameraOnWorld(it.pos);
                    }
                    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        st.showSelectionInspector = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删")) pendingDelete = i;
                    ImGui::PopID();
                }
                if (pendingDelete >= 0) {
                    st.selectSingleInteractable(pendingDelete);
                    st.deleteSelection();
                }
            }
            ImGui::EndChild();
            if (!st.objMgrInteractablePicks.empty() && ImGui::CollapsingHeader("批量编辑勾选交互物", ImGuiTreeNodeFlags_DefaultOpen)) {
                static float batchRadius = 1.6f;
                static float batchMaxHp = 250.0f;
                static float batchEffect = 25.0f;
                static bool batchActive = true;
                static bool batchBlocks = false;
                static float batchTargetX = 16.0f, batchTargetY = 16.0f;
                static float batchExplosionR = 0.0f, batchExplosionDmg = 0.0f;
                static float batchArmor = 0.0f;
                static int batchLumber = 0;
                static char batchLoot[128] = "";
                static char batchLinked[128] = "";
                static char batchSfxHit[128] = "";
                static char batchSfxDeath[128] = "";
                static bool batchClearText = false;
                static bool bRadiusE = false, bMaxHpE = false, bEffectE = false, bActiveE = false, bBlocksE = false;
                static bool bTargetE = false, bExplosionRE = false, bExplosionDmgE = false, bArmorE = false, bLumberE = false;
                ImGui::Checkbox("改半径##inter", &bRadiusE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::SliderFloat("半径##inter", &batchRadius, 0.5f, 8.0f);
                ImGui::SameLine();
                ImGui::Checkbox("改HP##inter", &bMaxHpE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::InputFloat("最大HP##inter", &batchMaxHp, 10.0f, 100.0f);
                ImGui::SameLine();
                ImGui::Checkbox("改效果##inter", &bEffectE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::InputFloat("效果值##inter", &batchEffect, 1.0f, 10.0f);
                ImGui::Checkbox("改激活##inter", &bActiveE); ImGui::SameLine(); ImGui::Checkbox("激活##inter", &batchActive);
                ImGui::SameLine(); ImGui::Checkbox("改阻挡##inter", &bBlocksE); ImGui::SameLine(); ImGui::Checkbox("阻挡寻路##inter", &batchBlocks);
                ImGui::Checkbox("改目标##inter", &bTargetE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("目标X##inter", &batchTargetX, 0.1f);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("目标Y##inter", &batchTargetY, 0.1f);
                ImGui::SameLine();
                ImGui::Checkbox("改爆炸半径##inter", &bExplosionRE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::InputFloat("爆炸半径##inter", &batchExplosionR, 0.1f, 1.0f);
                ImGui::SameLine();
                ImGui::Checkbox("改爆炸伤害##inter", &bExplosionDmgE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::InputFloat("爆炸伤害##inter", &batchExplosionDmg, 1.0f, 10.0f);
                ImGui::Checkbox("改护甲##inter", &bArmorE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::InputFloat("护甲##inter", &batchArmor, 1.0f, 5.0f);
                ImGui::SameLine();
                ImGui::Checkbox("改木材##inter", &bLumberE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::InputInt("木材产出##inter", &batchLumber);
                ImGui::SetNextItemWidth(220); ImGui::InputTextWithHint("掉落表##inter", "留空=不修改 loot_table_id", batchLoot, sizeof(batchLoot));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(220); ImGui::InputTextWithHint("链接ID##inter", "留空=不修改 linked_id", batchLinked, sizeof(batchLinked));
                ImGui::SetNextItemWidth(220); ImGui::InputTextWithHint("受击音效##inter", "留空=不修改 sfx_hit", batchSfxHit, sizeof(batchSfxHit));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(220); ImGui::InputTextWithHint("死亡音效##inter", "留空=不修改 sfx_death", batchSfxDeath, sizeof(batchSfxDeath));
                ImGui::SameLine();
                ImGui::Checkbox("空文本=清空##inter", &batchClearText);
                ImGui::SameLine();
                if (ImGui::SmallButton("应用到勾选")) {
                    auto before = st.project.interactables;
                    auto after = before;
                    for (int idx : st.objMgrInteractablePicks) {
                        if (idx < 0 || idx >= static_cast<int>(after.size())) continue;
                        auto& e = after[static_cast<std::size_t>(idx)];
                        if (bRadiusE) e.radius = batchRadius;
                        if (bMaxHpE) {
                            e.maxHp = std::max(1.0f, batchMaxHp);
                            e.hp = std::min(e.hp, e.maxHp);
                        }
                        if (bEffectE) e.effectValue = batchEffect;
                        if (bActiveE) e.active = batchActive;
                        if (bBlocksE) e.blocksPath = batchBlocks;
                        if (bTargetE) e.targetPos = {batchTargetX, batchTargetY};
                        if (bExplosionRE) e.explosionRadius = std::max(0.0f, batchExplosionR);
                        if (bExplosionDmgE) e.explosionDamage = std::max(0.0f, batchExplosionDmg);
                        if (bArmorE) e.armor = std::max(0.0f, batchArmor);
                        if (bLumberE) e.lumberYield = std::max(0, batchLumber);
                        if (batchClearText || batchLoot[0]) e.lootTableId = batchLoot;
                        if (batchClearText || batchLinked[0]) e.linkedId = batchLinked;
                        if (batchClearText || batchSfxHit[0]) e.sfxHit = batchSfxHit;
                        if (batchClearText || batchSfxDeath[0]) e.sfxDeath = batchSfxDeath;
                    }
                    if (bRadiusE || bMaxHpE || bEffectE || bActiveE || bBlocksE || bTargetE || bExplosionRE || bExplosionDmgE ||
                        bArmorE || bLumberE || batchClearText || batchLoot[0] || batchLinked[0] || batchSfxHit[0] || batchSfxDeath[0]) {
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "批量修改交互物属性",
                            [&st, after]() { st.project.interactables = after; st.projectDirty = true; },
                            [&st, before]() { st.project.interactables = before; st.projectDirty = true; }
                        ));
                    } else {
                        st.statusBanner = "未勾选任何参与修改的字段";
                    }
                }
            }
            ImGui::EndTabItem();
        }
        // 4. Regions
        if (ImGui::BeginTabItem(std::format("区域 ({})", st.project.terrain.regions().size()).c_str())) {
            for (auto it = st.objMgrRegionPicks.begin(); it != st.objMgrRegionPicks.end();) {
                if (*it < 0 || *it >= static_cast<int>(st.project.terrain.regions().size())) it = st.objMgrRegionPicks.erase(it);
                else ++it;
            }
            if (!st.objMgrRegionPicks.empty()) {
                ImGui::TextColored({0.45f, 0.92f, 1.0f, 1.0f}, "已勾选 %zu 个区域", st.objMgrRegionPicks.size());
                ImGui::SameLine();
                if (ImGui::SmallButton("全选区域")) {
                    st.objMgrRegionPicks.clear();
                    for (int i = 0; i < static_cast<int>(st.project.terrain.regions().size()); ++i) st.objMgrRegionPicks.insert(i);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("清空勾选##reg")) st.objMgrRegionPicks.clear();
                ImGui::SameLine();
                if (ImGui::SmallButton("删除勾选##reg")) {
                    auto picks = st.objMgrRegionPicks;
                    st.requestConfirm("删除勾选的区域", std::format("确定删除 {} 个区域？该操作可撤销。", picks.size()), [&st, picks]() {
                        auto before = st.project.terrain.regions();
                        auto after = before;
                        for (auto rit = picks.rbegin(); rit != picks.rend(); ++rit) {
                            if (*rit >= 0 && *rit < static_cast<int>(after.size())) after.erase(after.begin() + *rit);
                        }
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            std::format("批量删除 {} 个区域", picks.size()),
                            [&st, after]() { st.project.terrain.regions() = after; st.selectedRegions.clear(); st.selectedRegionIdx = -1; st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.regions() = before; st.selectedRegions.clear(); st.selectedRegionIdx = -1; st.projectDirty = true; }
                        ));
                        st.objMgrRegionPicks.clear();
                    });
                }
            }
            if (ImGui::BeginChild("ObjMgrRegions")) {
                auto& regs = st.project.terrain.regions();
                for (int i = 0; i < static_cast<int>(regs.size()); ++i) {
                    auto& r = regs[static_cast<std::size_t>(i)];
                    if (!ContainsCaseInsensitive(r.name, q) && !ContainsCaseInsensitive(r.id, q)) continue;
                    ImGui::PushID(i);
                    bool picked = st.objMgrRegionPicks.count(i) != 0;
                    if (ImGui::Checkbox("##pick", &picked)) {
                        if (picked) st.objMgrRegionPicks.insert(i);
                        else st.objMgrRegionPicks.erase(i);
                    }
                    ImGui::SameLine();
                    if (ImGui::Selectable(std::format("{} ({}) [引用 {}]", r.name, r.id,
                                                       CountTriggerLiteralReferences(st.project.triggers, r.id)).c_str(), st.selectedRegionIdx == i)) {
                        st.selectedRegionIdx = i;
                        st.focusCameraOnWorld(r.bounds.center(), 20.0f);
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            if (!st.objMgrRegionPicks.empty() && ImGui::CollapsingHeader("批量编辑勾选区域", ImGuiTreeNodeFlags_DefaultOpen)) {
                static int batchWeather = -1;
                static int batchReverb = 0;
                static float batchWet = -1.0f;
                static float batchDecay = -1.0f;
                static float batchColor[4] = {0.2f, 0.75f, 1.0f, 0.35f};
                static char batchAmbient[128] = "";
                static bool batchClearAmbient = false;
                static bool bWeatherE = false, bReverbE = false, bWetE = false, bDecayE = false, bColorE = false;
                static const char* kWeather[] = {"跟随地图", "晴朗", "降雨", "降雪", "浓雾"};
                static const char* kReverb[] = {"无混响", "洞穴", "森林", "大厅"};
                ImGui::Checkbox("改天气##reg", &bWeatherE); ImGui::SameLine();
                ImGui::SetNextItemWidth(140); ImGui::Combo("天气##reg", &batchWeather, kWeather, 5);
                ImGui::SameLine();
                ImGui::Checkbox("改声学##reg", &bReverbE); ImGui::SameLine();
                ImGui::SetNextItemWidth(140); ImGui::Combo("声学##reg", &batchReverb, kReverb, 4);
                ImGui::Checkbox("改湿度##reg", &bWetE); ImGui::SameLine();
                ImGui::SetNextItemWidth(140); ImGui::SliderFloat("湿度##reg", &batchWet, -1.0f, 2.0f, "%.2f");
                ImGui::SameLine();
                ImGui::Checkbox("改尾巴##reg", &bDecayE); ImGui::SameLine();
                ImGui::SetNextItemWidth(140); ImGui::SliderFloat("尾巴##reg", &batchDecay, -1.0f, 1.8f, "%.2f");
                ImGui::Checkbox("改颜色##reg", &bColorE); ImGui::SameLine();
                ImGui::ColorEdit4("颜色##reg", batchColor, ImGuiColorEditFlags_NoInputs);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(220); ImGui::InputTextWithHint("环境音##reg", "留空=不修改 ambient_sound", batchAmbient, sizeof(batchAmbient));
                ImGui::SameLine();
                ImGui::Checkbox("空=清空##reg", &batchClearAmbient);
                ImGui::SameLine();
                if (ImGui::SmallButton("应用到勾选##reg")) {
                    auto before = st.project.terrain.regions();
                    auto after = before;
                    for (int idx : st.objMgrRegionPicks) {
                        if (idx < 0 || idx >= static_cast<int>(after.size())) continue;
                        auto& e = after[static_cast<std::size_t>(idx)];
                        if (bWeatherE) e.weather = batchWeather;
                        if (bReverbE) e.reverb = std::clamp(batchReverb, 0, 3);
                        if (bColorE) e.color = Color4{batchColor[0], batchColor[1], batchColor[2], batchColor[3]};
                        if (batchClearAmbient || batchAmbient[0]) e.ambientSound = batchAmbient;
                        if (bWetE) e.reverbWet = batchWet < 0.0f ? -1.0f : std::clamp(batchWet, 0.0f, 2.0f);
                        if (bDecayE) e.reverbDecay = batchDecay < 0.0f ? -1.0f : std::clamp(batchDecay, 0.0f, 1.8f);
                    }
                    if (bWeatherE || bReverbE || bWetE || bDecayE || bColorE || batchClearAmbient || batchAmbient[0]) {
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "批量修改区域天气/声学",
                            [&st, after]() { st.project.terrain.regions() = after; st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.regions() = before; st.projectDirty = true; }
                        ));
                    } else {
                        st.statusBanner = "未勾选任何参与修改的字段";
                    }
                }
            }
            ImGui::EndTabItem();
        }
        // 5. Camera presets
        if (ImGui::BeginTabItem(std::format("镜头预设 ({})", st.project.terrain.cameraPresets().size()).c_str())) {
            for (auto it = st.objMgrCameraPicks.begin(); it != st.objMgrCameraPicks.end();) {
                if (*it < 0 || *it >= static_cast<int>(st.project.terrain.cameraPresets().size())) it = st.objMgrCameraPicks.erase(it);
                else ++it;
            }
            if (!st.objMgrCameraPicks.empty()) {
                ImGui::TextColored({0.45f, 0.92f, 1.0f, 1.0f}, "已勾选 %zu 个镜头", st.objMgrCameraPicks.size());
                ImGui::SameLine();
                if (ImGui::SmallButton("全选镜头")) {
                    st.objMgrCameraPicks.clear();
                    for (int i = 0; i < static_cast<int>(st.project.terrain.cameraPresets().size()); ++i) st.objMgrCameraPicks.insert(i);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("清空勾选##cam")) st.objMgrCameraPicks.clear();
                ImGui::SameLine();
                if (ImGui::SmallButton("删除勾选##cam")) {
                    auto picks = st.objMgrCameraPicks;
                    st.requestConfirm("删除勾选的镜头预设", std::format("确定删除 {} 个镜头预设？该操作可撤销。", picks.size()), [&st, picks]() {
                        auto before = st.project.terrain.cameraPresets();
                        auto after = before;
                        for (auto rit = picks.rbegin(); rit != picks.rend(); ++rit) {
                            if (*rit >= 0 && *rit < static_cast<int>(after.size())) after.erase(after.begin() + *rit);
                        }
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            std::format("批量删除 {} 个镜头预设", picks.size()),
                            [&st, after]() { st.project.terrain.cameraPresets() = after; st.selectedCameras.clear(); st.selectedCameraIdx = -1; st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.cameraPresets() = before; st.selectedCameras.clear(); st.selectedCameraIdx = -1; st.projectDirty = true; }
                        ));
                        st.objMgrCameraPicks.clear();
                    });
                }
            }
            if (ImGui::BeginChild("ObjMgrCameras")) {
                auto& cams = st.project.terrain.cameraPresets();
                for (int i = 0; i < static_cast<int>(cams.size()); ++i) {
                    auto& c = cams[static_cast<std::size_t>(i)];
                    if (!ContainsCaseInsensitive(c.name, q) && !ContainsCaseInsensitive(c.id, q)) continue;
                    ImGui::PushID(i);
                    bool picked = st.objMgrCameraPicks.count(i) != 0;
                    if (ImGui::Checkbox("##pick", &picked)) {
                        if (picked) st.objMgrCameraPicks.insert(i);
                        else st.objMgrCameraPicks.erase(i);
                    }
                    ImGui::SameLine();
                    if (ImGui::Selectable(std::format("{} ({}) [引用 {}]", c.name, c.id,
                                                       CountTriggerLiteralReferences(st.project.triggers, c.id)).c_str(), false)) {
                        st.smoothJumpToCamera(c);
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            if (!st.objMgrCameraPicks.empty() && ImGui::CollapsingHeader("批量编辑勾选镜头", ImGuiTreeNodeFlags_DefaultOpen)) {
                static float batchFov = 45.0f, batchRoll = 0.0f, batchTransition = 0.5f;
                static float batchNear = 0.1f, batchFar = 400.0f;
                static float batchCamX = 16.0f, batchCamZ = 16.0f, batchDistance = 22.0f;
                static float batchYawDeg = 0.0f, batchPitchDeg = 49.0f;
                static int batchHotkey = 0;
                static bool bTargetE = false, bDistE = false, bOrientE = false, bHotkeyE = false;
                static bool bFovE = false, bRollE = false, bTransE = false, bClipE = false;
                ImGui::Checkbox("改目标##cam", &bTargetE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("目标X##cam", &batchCamX, 0.25f);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("目标Z##cam", &batchCamZ, 0.25f);
                ImGui::SameLine();
                ImGui::Checkbox("改距离##cam", &bDistE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("距离##cam", &batchDistance, 0.5f, 4.0f, 80.0f);
                ImGui::Checkbox("改朝向##cam", &bOrientE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("水平角##cam", &batchYawDeg, 1.0f, -180.0f, 180.0f, "%.0f°");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::DragFloat("俯角##cam", &batchPitchDeg, 1.0f, 10.0f, 89.0f, "%.0f°");
                ImGui::SameLine();
                ImGui::Checkbox("改热键##cam", &bHotkeyE); ImGui::SameLine();
                ImGui::SetNextItemWidth(90); ImGui::SliderInt("热键##cam", &batchHotkey, 0, 9, batchHotkey == 0 ? "无" : "Alt+%d");
                ImGui::Checkbox("改FOV##cam", &bFovE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::SliderFloat("FOV##cam", &batchFov, 20.0f, 100.0f, "%.1f°");
                ImGui::SameLine();
                ImGui::Checkbox("改Roll##cam", &bRollE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::SliderFloat("Roll##cam", &batchRoll, -45.0f, 45.0f, "%.1f°");
                ImGui::SameLine();
                ImGui::Checkbox("改过渡##cam", &bTransE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::SliderFloat("过渡##cam", &batchTransition, 0.0f, 3.0f, "%.2fs");
                ImGui::Checkbox("改裁剪##cam", &bClipE); ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::InputFloat("近裁剪##cam", &batchNear, 0.05f, 1.0f);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110); ImGui::InputFloat("远裁剪##cam", &batchFar, 10.0f, 50.0f);
                ImGui::SameLine();
                if (ImGui::SmallButton("应用到勾选##cam")) {
                    auto before = st.project.terrain.cameraPresets();
                    auto after = before;
                    const int slot = std::clamp(batchHotkey, 0, 9);
                    bool hotkeyConflict = false;
                    if (bHotkeyE && slot > 0) {
                        for (int pi = 0; pi < static_cast<int>(before.size()); ++pi) {
                            if (!st.objMgrCameraPicks.contains(pi) && before[static_cast<std::size_t>(pi)].hotkeySlot == slot) {
                                hotkeyConflict = true;
                                break;
                            }
                        }
                    }
                    if (bHotkeyE && hotkeyConflict) st.statusBanner = std::format("热键 Alt+{} 已被未选中的预设占用，热键字段未修改", slot);
                    for (int idx : st.objMgrCameraPicks) {
                        if (idx < 0 || idx >= static_cast<int>(after.size())) continue;
                        auto& e = after[static_cast<std::size_t>(idx)];
                        if (bTargetE) e.target = {batchCamX, e.target.y, batchCamZ};
                        if (bDistE) e.distance = std::clamp(batchDistance, 4.0f, 80.0f);
                        if (bOrientE) {
                            e.yaw = batchYawDeg * kDegToRadAux;
                            e.pitch = std::clamp(batchPitchDeg, 10.0f, 89.0f) * kDegToRadAux;
                        }
                        if (bHotkeyE && !hotkeyConflict) e.hotkeySlot = slot;
                        if (bFovE) e.fovDeg = std::clamp(batchFov, 20.0f, 100.0f);
                        if (bRollE) e.rollDeg = std::clamp(batchRoll, -45.0f, 45.0f);
                        if (bTransE) e.transitionSec = std::clamp(batchTransition, 0.0f, 3.0f);
                        if (bClipE) {
                            e.nearZ = std::clamp(batchNear, 0.05f, 5.0f);
                            e.farZ = std::max(e.nearZ + 10.0f, std::clamp(batchFar, 50.0f, 2000.0f));
                        }
                    }
                    if (bTargetE || bDistE || bOrientE || (bHotkeyE && !hotkeyConflict) || bFovE || bRollE || bTransE || bClipE) {
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "批量修改镜头预设",
                            [&st, after]() { st.project.terrain.cameraPresets() = after; st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.cameraPresets() = before; st.projectDirty = true; }
                        ));
                    } else if (!bHotkeyE || !hotkeyConflict) {
                        st.statusBanner = "未勾选任何参与修改的字段";
                    }
                }
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

} // namespace wce::editor
