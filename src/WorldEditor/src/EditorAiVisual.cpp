#include "WorldEditor/EditorState.hpp"
#include "ScriptRuntime/LuaSandboxVM.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace wce::editor {
namespace {

int AiInputTextCallback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* str = static_cast<std::string*>(data->UserData);
        str->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = str->data();
    }
    return 0;
}

bool AiInputStdString(const char* label, std::string& value, ImGuiInputTextFlags flags = 0) {
    flags |= ImGuiInputTextFlags_CallbackResize;
    if (value.capacity() < 64) value.reserve(64);
    return ImGui::InputText(label, value.data(), value.capacity() + 1, flags, AiInputTextCallback, &value);
}

std::string AiResolveStr(const ObjectDatabase& db, const std::string& id, const std::string& key, const std::string& fb = "") {
    auto v = db.resolveField(id, key);
    if (const auto* s = std::get_if<std::string>(&v)) return *s;
    return fb;
}

double AiResolveFloat(const ObjectDatabase& db, const std::string& id, const std::string& key, double fb = 0.0) {
    auto v = db.resolveField(id, key);
    if (const auto* d = std::get_if<double>(&v)) return *d;
    if (const auto* i = std::get_if<int64_t>(&v)) return static_cast<double>(*i);
    return fb;
}

bool AiResolveBool(const ObjectDatabase& db, const std::string& id, const std::string& key, bool fb = false) {
    auto v = db.resolveField(id, key);
    if (const auto* b = std::get_if<bool>(&v)) return *b;
    return fb;
}

std::string AiDisplayName(const ObjectDatabase& db, const std::string& id) {
    const std::string nk = AiResolveStr(db, id, "name_key", id);
    std::string disp = db.stringTable().lookup(nk);
    return disp.empty() ? id : disp;
}

void AiCommitField(EditorState& st, const std::string& oid, const std::string& key, const FieldValue& newVal, const std::string& desc = "") {
    const FieldValue oldVal = st.project.objectDb.resolveField(oid, key);
    const bool hadOverride = st.project.objectDb.isFieldOverridden(oid, key);
    const std::string label = desc.empty() ? ("修改 AI 字段 " + key) : desc;
    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
        label,
        [&st, oid, key, newVal]() { st.project.objectDb.setField(oid, key, newVal); st.projectDirty = true; },
        [&st, oid, key, oldVal, hadOverride]() {
            if (hadOverride) st.project.objectDb.setField(oid, key, oldVal);
            else st.project.objectDb.resetFieldToDefault(oid, key);
            st.projectDirty = true;
        }
    ));
}

struct AiProfileMeta {
    const char* key;
    const char* zh;
    const char* desc;
    ImVec4 col;
};

constexpr AiProfileMeta kAiProfileMetas[] = {
    {"player_controlled", "玩家控制",     "默认不主动追击巡逻，仅响应玩家指令或自动反击",     ImVec4(0.45f, 0.78f, 1.00f, 1.0f)},
    {"static_turret",     "固定炮塔/守卫", "原地不动，仅攻击射程内敌人",                       ImVec4(0.68f, 0.76f, 0.88f, 1.0f)},
    {"lane_attacker",     "路线进攻型",   "沿进攻路线推进，遇敌交战，不拉脱回巢",             ImVec4(1.00f, 0.56f, 0.34f, 1.0f)},
    {"guard_leash",       "领地警戒回巢", "警戒范围内追击，超出拉脱距离自动脱战回巢回血",     ImVec4(0.96f, 0.82f, 0.32f, 1.0f)},
    {"boss_caster",       "Boss 施法首领", "多阶段技能轮换 + 仇恨表 + 拉脱回巢",              ImVec4(0.82f, 0.44f, 1.00f, 1.0f)},
    {"skirmisher_flee",   "游击残血逃跑", "远程拉扯并在低血量时触发残血逃跑状态",             ImVec4(0.38f, 0.92f, 0.58f, 1.0f)},
};

const AiProfileMeta& FindAiProfileMeta(std::string_view key) {
    for (const auto& m : kAiProfileMetas) {
        if (m.key == key) return m;
    }
    return kAiProfileMetas[2];
}

struct BossPhaseItem {
    float hpThreshold = 0.5f;
    std::string abilityId;
    std::string banner;
};

std::vector<BossPhaseItem> ParseBossPhasesLocal(const std::string& raw) {
    std::vector<BossPhaseItem> out;
    std::size_t pos = 0;
    while (pos < raw.size()) {
        std::size_t semi = raw.find(';', pos);
        std::string seg = (semi == std::string::npos) ? raw.substr(pos) : raw.substr(pos, semi - pos);
        if (!seg.empty()) {
            std::size_t p1 = seg.find('|');
            std::size_t p2 = (p1 == std::string::npos) ? std::string::npos : seg.find('|', p1 + 1);
            BossPhaseItem r;
            try {
                r.hpThreshold = std::clamp(std::stof(p1 == std::string::npos ? seg : seg.substr(0, p1)), 0.05f, 0.95f);
            } catch (...) { r.hpThreshold = 0.5f; }
            if (p1 != std::string::npos) {
                r.abilityId = (p2 == std::string::npos) ? seg.substr(p1 + 1) : seg.substr(p1 + 1, p2 - p1 - 1);
            }
            if (p2 != std::string::npos) r.banner = seg.substr(p2 + 1);
            out.push_back(std::move(r));
        }
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
    return out;
}

std::string FormatBossPhasesLocal(const std::vector<BossPhaseItem>& rows) {
    std::string out;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (i) out += ";";
        out += std::format("{:.2f}|{}|{}", std::clamp(rows[i].hpThreshold, 0.05f, 0.95f), rows[i].abilityId, rows[i].banner);
    }
    return out;
}

void DrawArrowLine(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float thickness, const char* label = nullptr) {
    dl->AddLine(a, b, col, thickness);
    float dx = b.x - a.x, dy = b.y - a.y;
    float len = std::hypot(dx, dy);
    if (len > 4.0f) {
        float ux = dx / len, uy = dy / len;
        float px = -uy, py = ux;
        float sz = 7.5f;
        ImVec2 base{b.x - ux * sz, b.y - uy * sz};
        dl->AddTriangleFilled(b, {base.x + px * sz * 0.5f, base.y + py * sz * 0.5f},
                              {base.x - px * sz * 0.5f, base.y - py * sz * 0.5f}, col);
    }
    if (label && label[0] != '\0') {
        ImVec2 mid{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
        ImVec2 tsz = ImGui::CalcTextSize(label);
        dl->AddRectFilled({mid.x - tsz.x * 0.5f - 3.0f, mid.y - tsz.y * 0.5f - 2.0f},
                          {mid.x + tsz.x * 0.5f + 3.0f, mid.y + tsz.y * 0.5f + 2.0f},
                          IM_COL32(12, 16, 24, 215), 3.0f);
        dl->AddText({mid.x - tsz.x * 0.5f, mid.y - tsz.y * 0.5f}, col, label);
    }
}

// ===========================================================================
// Sub-tab A: Monster & Boss AI Visual FSM + Boss Phase Ruler
// ===========================================================================

void DrawMonsterAiSubTab(EditorState& st) {
    auto& db = st.project.objectDb;
    auto allUnits = db.listByKind("unit");

    // Top filter bar
    ImGui::SetNextItemWidth(175.0f);
    ImGui::InputTextWithHint("##AiUnitSearch", "搜索单位名称 / ID...", st.visAiUnitSearchBuf, sizeof(st.visAiUnitSearchBuf));
    ImGui::SameLine();
    static const char* kCatLabels[] = {"全部单位", "普通/精英怪物", "Boss 首领", "英雄"};
    ImGui::SetNextItemWidth(120.0f);
    ImGui::Combo("##AiUnitFilter", &st.visAiUnitFilter, kCatLabels, 4);
    ImGui::SameLine();
    ImGui::TextDisabled("提示：在 3D 视口选中单位时会自动画出 攻击射程(红) / 视野警戒(蓝) / 拉脱回巢(金) 半径圈");
    ImGui::Separator();

    std::vector<const ObjectRecord*> filtered;
    for (const auto* u : allUnits) {
        std::string disp = AiDisplayName(db, u->id);
        if (st.visAiUnitSearchBuf[0] != '\0' &&
            !ContainsCaseInsensitive(disp, st.visAiUnitSearchBuf) &&
            !ContainsCaseInsensitive(u->id, st.visAiUnitSearchBuf)) continue;
        bool isHero = AiResolveBool(db, u->id, "is_hero", false);
        std::string rank = AiResolveStr(db, u->id, "unit_rank", "normal");
        std::string prof = AiResolveStr(db, u->id, "ai_profile", "lane_attacker");
        bool isBoss = (rank == "boss" || prof == "boss_caster" || !AiResolveStr(db, u->id, "boss_phases", "").empty());
        if (st.visAiUnitFilter == 1 && (isHero || isBoss)) continue;
        if (st.visAiUnitFilter == 2 && !isBoss) continue;
        if (st.visAiUnitFilter == 3 && !isHero) continue;
        filtered.push_back(u);
    }

    if (st.visAiSelectedUnitId.empty() || !db.find(st.visAiSelectedUnitId) || db.find(st.visAiSelectedUnitId)->kind != "unit") {
        if (!filtered.empty()) st.visAiSelectedUnitId = filtered.front()->id;
        else if (!allUnits.empty()) st.visAiSelectedUnitId = allUnits.front()->id;
    }

    const float availW = ImGui::GetContentRegionAvail().x;
    const float leftW = 225.0f;
    const float rightW = 315.0f;
    const float midW = std::max(320.0f, availW - leftW - rightW - 16.0f);

    // Left: Unit List with AI Profile badges
    ImGui::BeginChild("AiUnitListPane", ImVec2(leftW, 0), true);
    ImGui::TextDisabled("共 %zu 个单位", filtered.size());
    ImGui::Separator();
    for (const auto* u : filtered) {
        const bool sel = (u->id == st.visAiSelectedUnitId);
        const std::string prof = AiResolveStr(db, u->id, "ai_profile", "lane_attacker");
        const auto& pm = FindAiProfileMeta(prof);
        ImGui::PushStyleColor(ImGuiCol_Text, pm.col);
        std::string lbl = std::format("[{}] {}##{}", pm.zh, AiDisplayName(db, u->id), u->id);
        if (ImGui::Selectable(lbl.c_str(), sel)) st.visAiSelectedUnitId = u->id;
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Middle: 6-State FSM Diagram + Boss Phase HP Bar Ruler
    ImGui::BeginChild("AiFsmCenterPane", ImVec2(midW, 0), true);
    if (const auto* rec = db.find(st.visAiSelectedUnitId); rec && rec->kind == "unit") {
        const std::string prof = AiResolveStr(db, rec->id, "ai_profile", "lane_attacker");
        const auto& pm = FindAiProfileMeta(prof);
        const float leash = static_cast<float>(AiResolveFloat(db, rec->id, "leash_range", 11.0));
        const float fleeHp = static_cast<float>(AiResolveFloat(db, rec->id, "flee_hp_ratio", 0.0));
        const float sight = static_cast<float>(AiResolveFloat(db, rec->id, "sight_range", 12.0));
        const float atkRng = static_cast<float>(AiResolveFloat(db, rec->id, "attack_range", 2.0));

        ImGui::TextColored(pm.col, "状态机流程预览: %s  (%s)", AiDisplayName(db, rec->id).c_str(), pm.zh);
        ImGui::TextDisabled("%s", pm.desc);

        // FSM Canvas
        const float fsmW = std::max(300.0f, ImGui::GetContentRegionAvail().x);
        const float fsmH = 225.0f;
        const ImVec2 c0 = ImGui::GetCursorScreenPos();
        const ImVec2 c1{c0.x + fsmW, c0.y + fsmH};
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilledMultiColor(c0, c1, IM_COL32(16, 20, 30, 245), IM_COL32(16, 20, 30, 245),
                                    IM_COL32(10, 13, 20, 250), IM_COL32(10, 13, 20, 250));
        dl->AddRect(c0, c1, IM_COL32(82, 112, 152, 180), 6.0f, 0, 1.4f);

        const bool usesPatrol = (prof != "static_turret");
        const bool usesChase  = (prof != "static_turret" && prof != "player_controlled");
        const bool usesLeash  = (prof == "guard_leash" || prof == "boss_caster" || prof == "skirmisher_flee");
        const bool usesFlee   = (prof == "skirmisher_flee" || fleeHp > 0.01f);

        struct FsmNode { const char* title; const char* sub; ImVec2 rel; bool active; ImU32 col; };
        const FsmNode nodes[6] = {
            {"1. 待机警戒", "Idle",        {0.14f, 0.25f}, true,       IM_COL32(120, 195, 255, 245)},
            {"2. 巡逻行进", "Patrol",      {0.14f, 0.74f}, usesPatrol, IM_COL32(110, 225, 190, 245)},
            {"3. 仇恨追击", "Chase",       {0.50f, 0.25f}, usesChase,  IM_COL32(255, 186, 78,  245)},
            {"4. 战斗交锋", "Combat",      {0.84f, 0.25f}, true,       IM_COL32(255, 96,  82,  245)},
            {"5. 残血逃跑", "Flee",        {0.84f, 0.74f}, usesFlee,   IM_COL32(115, 238, 135, 245)},
            {"6. 脱战回巢", "ReturnLeash", {0.50f, 0.74f}, usesLeash,  IM_COL32(255, 224, 92,  245)},
        };
        constexpr float nw = 96.0f, nh = 42.0f;
        ImVec2 centers[6];
        for (int i = 0; i < 6; ++i) {
            centers[i] = {c0.x + nodes[i].rel.x * fsmW, c0.y + nodes[i].rel.y * fsmH};
        }

        // Edges
        auto edgeCol = [](bool on, ImU32 activeC) { return on ? activeC : IM_COL32(90, 98, 112, 85); };
        DrawArrowLine(dl, {centers[0].x, centers[0].y + nh * 0.5f}, {centers[1].x, centers[1].y - nh * 0.5f},
                      edgeCol(usesPatrol, IM_COL32(110, 225, 190, 210)), usesPatrol ? 1.8f : 1.0f, "巡逻点");
        std::string sightLbl = std::format("发现<{:.0f}m", sight);
        DrawArrowLine(dl, {centers[0].x + nw * 0.5f, centers[0].y}, {centers[2].x - nw * 0.5f, centers[2].y},
                      edgeCol(usesChase, IM_COL32(255, 196, 92, 225)), usesChase ? 2.0f : 1.0f, sightLbl.c_str());
        std::string atkLbl = std::format("射程≤{:.1f}m", atkRng);
        DrawArrowLine(dl, {centers[2].x + nw * 0.5f, centers[2].y}, {centers[3].x - nw * 0.5f, centers[3].y},
                      edgeCol(true, IM_COL32(255, 118, 92, 230)), 2.2f, atkLbl.c_str());
        std::string fleeLbl = std::format("HP<{:.0f}%", fleeHp * 100.0f);
        DrawArrowLine(dl, {centers[3].x, centers[3].y + nh * 0.5f}, {centers[4].x, centers[4].y - nh * 0.5f},
                      edgeCol(usesFlee, IM_COL32(115, 238, 135, 230)), usesFlee ? 2.0f : 1.0f, fleeLbl.c_str());
        std::string leashLbl = std::format("离巢>{:.0f}m", leash);
        DrawArrowLine(dl, {centers[2].x, centers[2].y + nh * 0.5f}, {centers[5].x, centers[5].y - nh * 0.5f},
                      edgeCol(usesLeash, IM_COL32(255, 224, 92, 230)), usesLeash ? 2.0f : 1.0f, leashLbl.c_str());
        DrawArrowLine(dl, {centers[5].x - nw * 0.5f, centers[5].y}, {centers[0].x + nw * 0.35f, centers[0].y + nh * 0.5f},
                      edgeCol(usesLeash, IM_COL32(150, 210, 255, 180)), usesLeash ? 1.6f : 1.0f, "满血复位");

        // Nodes
        for (int i = 0; i < 6; ++i) {
            ImVec2 p0{centers[i].x - nw * 0.5f, centers[i].y - nh * 0.5f};
            ImVec2 p1{centers[i].x + nw * 0.5f, centers[i].y + nh * 0.5f};
            ImU32 fill = nodes[i].active ? IM_COL32(24, 32, 46, 245) : IM_COL32(20, 22, 26, 150);
            ImU32 bd   = nodes[i].active ? nodes[i].col : IM_COL32(85, 92, 105, 110);
            dl->AddRectFilled(p0, p1, fill, 6.0f);
            dl->AddRect(p0, p1, bd, 6.0f, 0, nodes[i].active ? 2.0f : 1.0f);
            ImVec2 tsz = ImGui::CalcTextSize(nodes[i].title);
            dl->AddText({centers[i].x - tsz.x * 0.5f, p0.y + 6.0f}, nodes[i].active ? IM_COL32(245, 248, 255, 250) : IM_COL32(130, 136, 148, 170), nodes[i].title);
            ImVec2 ssz = ImGui::CalcTextSize(nodes[i].sub);
            dl->AddText({centers[i].x - ssz.x * 0.5f, p0.y + 23.0f}, bd, nodes[i].sub);
        }
        ImGui::Dummy({fsmW, fsmH + 6.0f});

        ImGui::Separator();

        // Boss Phase HP Bar Ruler
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.34f, 1.0f), "Boss 多阶段血条刻度尺 (boss_phases)");
        auto phases = ParseBossPhasesLocal(AiResolveStr(db, rec->id, "boss_phases", ""));
        std::sort(phases.begin(), phases.end(), [](const BossPhaseItem& a, const BossPhaseItem& b) {
            return a.hpThreshold > b.hpThreshold;
        });

        const float barW = std::max(260.0f, ImGui::GetContentRegionAvail().x);
        const float barH = 34.0f;
        ImVec2 b0 = ImGui::GetCursorScreenPos();
        ImVec2 b1{b0.x + barW, b0.y + barH};
        dl->AddRectFilledMultiColor(b0, b1, IM_COL32(168, 34, 38, 235), IM_COL32(62, 18, 28, 235),
                                    IM_COL32(124, 22, 26, 245), IM_COL32(42, 12, 18, 245));
        dl->AddRect(b0, b1, IM_COL32(235, 192, 86, 220), 4.0f, 0, 1.4f);
        dl->AddText({b0.x + 6.0f, b0.y + 9.0f}, IM_COL32(255, 235, 220, 200), "100% HP");
        dl->AddText({b1.x - 46.0f, b0.y + 9.0f}, IM_COL32(255, 180, 180, 200), "0% HP");
        for (int pi = 0; pi < static_cast<int>(phases.size()); ++pi) {
            const float x = b0.x + (1.0f - phases[static_cast<std::size_t>(pi)].hpThreshold) * barW;
            dl->AddLine({x, b0.y - 2.0f}, {x, b1.y + 2.0f}, IM_COL32(255, 232, 92, 255), 2.4f);
            dl->AddTriangleFilled({x, b0.y - 2.0f}, {x - 5.0f, b0.y - 10.0f}, {x + 5.0f, b0.y - 10.0f}, IM_COL32(255, 224, 82, 255));
            std::string tag = std::format("P{} {:.0f}%", pi + 1, phases[static_cast<std::size_t>(pi)].hpThreshold * 100.0f);
            dl->AddText({std::clamp(x - 18.0f, b0.x + 4.0f, b1.x - 56.0f), b0.y + 10.0f}, IM_COL32(255, 248, 190, 255), tag.c_str());
        }
        ImGui::Dummy({barW, barH + 8.0f});

        // Editable Boss Phase Rows
        ImGui::BeginDisabled(rec->readOnly);
        auto abilities = db.listByKind("ability");
        bool phaseChanged = false;
        int removePhase = -1;
        for (int pi = 0; pi < static_cast<int>(phases.size()); ++pi) {
            auto& ph = phases[static_cast<std::size_t>(pi)];
            ImGui::PushID(pi + 900);
            ImGui::Text("P%d", pi + 1);
            ImGui::SameLine();
            float pct = ph.hpThreshold * 100.0f;
            ImGui::SetNextItemWidth(76.0f);
            if (ImGui::SliderFloat("##phPct", &pct, 5.0f, 95.0f, "%.0f%%")) {
                ph.hpThreshold = pct * 0.01f;
                phaseChanged = true;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(145.0f);
            std::string abLbl = ph.abilityId.empty() ? "<无技能>" : AiDisplayName(db, ph.abilityId);
            if (ImGui::BeginCombo("##phAb", abLbl.c_str())) {
                if (ImGui::Selectable("<无技能>", ph.abilityId.empty())) { ph.abilityId.clear(); phaseChanged = true; }
                for (const auto* ab : abilities) {
                    if (ImGui::Selectable((AiDisplayName(db, ab->id) + "##" + ab->id).c_str(), ph.abilityId == ab->id)) {
                        ph.abilityId = ab->id;
                        phaseChanged = true;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - 42.0f));
            if (AiInputStdString("##phBan", ph.banner, ImGuiInputTextFlags_EnterReturnsTrue)) phaseChanged = true;
            ImGui::SameLine();
            if (ImGui::SmallButton("×")) removePhase = pi;
            ImGui::PopID();
        }
        if (removePhase >= 0) {
            phases.erase(phases.begin() + removePhase);
            phaseChanged = true;
        }
        if (ImGui::SmallButton("+ 添加 Boss 阶段")) {
            float nextTh = phases.empty() ? 0.65f : std::max(0.15f, phases.back().hpThreshold - 0.25f);
            phases.push_back({nextTh, "", "首领进入狂暴阶段！"});
            phaseChanged = true;
        }
        if (phaseChanged && !rec->readOnly) {
            AiCommitField(st, rec->id, "boss_phases", FormatBossPhasesLocal(phases), "修改 Boss 阶段表");
        }
        ImGui::EndDisabled();
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right: AI Parameters Inspector
    ImGui::BeginChild("AiUnitPropsPane", ImVec2(0, 0), true);
    if (const auto* rec = db.find(st.visAiSelectedUnitId); rec && rec->kind == "unit") {
        ImGui::Text("%s", AiDisplayName(db, rec->id).c_str());
        ImGui::TextDisabled("%s", rec->id.c_str());
        if (rec->readOnly) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.28f, 1.0f));
            if (ImGui::Button("⚡ 派生为可编辑自定义单位", ImVec2(-1, 0))) {
                std::string newId;
                for (int n = 1; n < 10000; ++n) {
                    std::string cand = "unit.custom.ai_" + std::to_string(n);
                    if (!db.find(cand)) { newId = cand; break; }
                }
                if (!newId.empty() && db.createDerived(newId, rec->id)) {
                    st.visAiSelectedUnitId = newId;
                    std::string baseId = rec->id;
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "派生自定义 AI 单位 " + newId,
                        [&st, newId, baseId]() { st.project.objectDb.createDerived(newId, baseId); st.visAiSelectedUnitId = newId; st.projectDirty = true; },
                        [&st, newId]() { st.project.objectDb.deleteObject(newId, true); st.projectDirty = true; }
                    ));
                    st.projectDirty = true;
                }
            }
            ImGui::PopStyleColor();
        }
        ImGui::Separator();

        ImGui::BeginDisabled(rec->readOnly);
        std::string curProf = AiResolveStr(db, rec->id, "ai_profile", "lane_attacker");
        if (ImGui::BeginCombo("AI 行为模式", FindAiProfileMeta(curProf).zh)) {
            for (const auto& m : kAiProfileMetas) {
                ImGui::PushStyleColor(ImGuiCol_Text, m.col);
                if (ImGui::Selectable(std::format("{} ({})", m.zh, m.key).c_str(), curProf == m.key)) {
                    AiCommitField(st, rec->id, "ai_profile", std::string(m.key), "修改单位 AI 模式");
                }
                ImGui::PopStyleColor();
            }
            ImGui::EndCombo();
        }

        float leash = static_cast<float>(AiResolveFloat(db, rec->id, "leash_range", 11.0));
        if (ImGui::SliderFloat("拉脱回巢距离 (m)", &leash, 2.0f, 45.0f, "%.1f m")) {
            AiCommitField(st, rec->id, "leash_range", static_cast<double>(leash), "修改怪物 AI 拉脱距离");
        }
        float fleePct = static_cast<float>(AiResolveFloat(db, rec->id, "flee_hp_ratio", 0.0) * 100.0);
        if (ImGui::SliderFloat("残血逃跑血线", &fleePct, 0.0f, 80.0f, "%.0f%%")) {
            AiCommitField(st, rec->id, "flee_hp_ratio", static_cast<double>(fleePct) * 0.01, "修改怪物 AI 逃跑血线");
        }
        float sight = static_cast<float>(AiResolveFloat(db, rec->id, "sight_range", 12.0));
        if (ImGui::SliderFloat("视野 / 警戒半径 (m)", &sight, 3.0f, 35.0f, "%.1f m")) {
            AiCommitField(st, rec->id, "sight_range", static_cast<double>(sight), "修改怪物 AI 视野半径");
        }
        float atkRng = static_cast<float>(AiResolveFloat(db, rec->id, "attack_range", 2.0));
        if (ImGui::SliderFloat("攻击射程 (m)", &atkRng, 1.0f, 24.0f, "%.1f m")) {
            AiCommitField(st, rec->id, "attack_range", static_cast<double>(atkRng), "修改怪物 AI 攻击射程");
        }
        std::string aiScript = AiResolveStr(db, rec->id, "ai_script", "");
        if (AiInputStdString("绑定 AI 脚本标签", aiScript, ImGuiInputTextFlags_EnterReturnsTrue)) {
            AiCommitField(st, rec->id, "ai_script", aiScript, "修改单位 AI 脚本标签");
        }
        HelpTooltip("匹配 custom.lua 中的 Engine.RegisterAI(tag, fn)，留空则按默认 FSM 运行");
        ImGui::EndDisabled();
    }
    ImGui::EndChild();
}

// ===========================================================================
// Sub-tab B: Hero Auto-AI Policy + Visual Rule Builder -> Engine.RegisterAI
// ===========================================================================

std::string GenerateVisualAiLuaBlock(const std::string& tag, const std::vector<EditorState::VisualAiRuleRow>& rules) {
    std::ostringstream oss;
    oss << "-- [VisualAI:BEGIN " << tag << "]\n";
    oss << "Engine.RegisterAI(\"" << tag << "\", function(unit, kind)\n";
    oss << "    local foe = Engine.FindNearestEnemy(unit, 16)\n";
    oss << "    local hp = Engine.GetUnitHpRatio and Engine.GetUnitHpRatio(unit) or 1.0\n";
    oss << "    local mana = Engine.GetUnitManaRatio and Engine.GetUnitManaRatio(unit) or 1.0\n";
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const auto& r = rules[i];
        std::string condExpr = "true";
        if (r.condType == 0) condExpr = std::format("hp < {:.2f}", std::clamp(r.condVal * 0.01f, 0.05f, 0.99f));
        else if (r.condType == 1) condExpr = std::format("mana >= {:.2f}", std::clamp(r.condVal * 0.01f, 0.0f, 1.0f));
        else if (r.condType == 2) condExpr = std::format("foe ~= 0 and Engine.DistanceBetweenUnits(unit, foe) <= {:.1f}", std::max(1.0f, r.condVal));
        else if (r.condType == 3) condExpr = std::format("Engine.CountNearbyEnemies and Engine.CountNearbyEnemies(unit, 10) >= {}", std::max(1, static_cast<int>(r.condVal)));

        oss << "    -- 规则 " << (i + 1) << "\n";
        oss << "    if " << condExpr << " then\n";
        if (r.actionType == 0 && !r.abilityId.empty()) {
            oss << "        if foe ~= 0 then Engine.CastAbilityOnUnit(unit, \"" << r.abilityId << "\", foe) end\n";
        } else if (r.actionType == 1) {
            oss << "        if foe ~= 0 then Engine.AutoCastAbilities(unit, foe) end\n";
        } else if (r.actionType == 2) {
            oss << "        Engine.HeroAutoManage(unit)\n";
        } else {
            oss << "        if foe ~= 0 then Engine.OrderAttackUnit(unit, foe) end\n";
        }
        if (r.takeOver) oss << "        return true\n";
        oss << "    end\n";
    }
    oss << "    return false\n";
    oss << "end)\n";
    oss << "-- [VisualAI:END " << tag << "]\n";
    return oss.str();
}

void DrawHeroAiAndRulesSubTab(EditorState& st) {
    const float leftW = std::clamp(ImGui::GetContentRegionAvail().x * 0.44f, 300.0f, 440.0f);

    // Left: Built-in Hero Auto-AI Policy (Persisted in MapProject::balance!)
    ImGui::BeginChild("HeroAutoPolicyPane", ImVec2(leftW, 0), true);
    ImGui::TextColored(ImVec4(0.45f, 0.86f, 1.0f, 1.0f), "🦸 英雄自动托管 AI 策略 (随地图保存并实时生效)");
    ImGui::Separator();

    auto& bal = st.project.balance;
    auto commitBal = [&](const char* desc, const GameBalanceConfig& before) {
        GameBalanceConfig after = st.project.balance;
        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
            desc,
            [&st, after]() { st.project.balance = after; if (st.pieRunning && st.pieSim) st.pieSim->balanceConfig() = after; st.projectDirty = true; },
            [&st, before]() { st.project.balance = before; if (st.pieRunning && st.pieSim) st.pieSim->balanceConfig() = before; st.projectDirty = true; }
        ));
        if (st.pieRunning && st.pieSim) st.pieSim->balanceConfig() = after;
        st.projectDirty = true;
    };

    auto balBool = [&](const char* lbl, bool& field, const char* tip) {
        GameBalanceConfig before = bal;
        if (ImGui::Checkbox(lbl, &field)) commitBal(lbl, before);
        if (tip) HelpTooltip(tip);
    };

    balBool("开局默认开启玩家1英雄自动托管", bal.heroAiDefaultEnabled, "进入地图或试玩时自动启用 HeroAutoAI");
    balBool("自动分配技能点与天赋点", bal.heroAiAutoSpendPoints, "英雄升级时自动学习技能等级与可学天赋");
    balBool("自动职业评分换装", bal.heroAiAutoEquip, "按九大职业属性权重自动穿戴背包里更强装备");
    balBool("战斗中自动使用红/蓝药水", bal.heroAiAutoUsePotions, "血量或法力低于下方阈值时自动喝药");
    balBool("脱战自动拾取地面掉落", bal.heroAiAutoLoot, "周围无敌对单位时自动走向并拾取地面装备");
    balBool("脱战自动进入对应等级副本刷图（Lv.40+）", bal.heroAiAutoDungeon, "40级及以上持续脱战超过等待秒数后自动进入对应等级与难度的副本");
    balBool("自动修理装备", bal.heroAiAutoRepair, "AI模式下装备耐久损失超20%或有装备损坏时自动扣金币修理（含组队辅助英雄）");
    balBool("自动出售全队不可用装备", bal.heroAiAutoSellUnusable, "AI模式下自动卖掉主英雄和所有队友都不能使用或已淘汰的背包装备");
    balBool("自动购买高阶装备（主英雄与队友）", bal.heroAiAutoBuyUpgrades, "脱战且金币充足时自动前往友好商店为主英雄与队友购买可穿戴的高等级升级装备");
    balBool("自动附魔装备（主英雄与队友）", bal.heroAiAutoEnchant, "脱战时自动前往附魔商人分解多余装备获取材料，并为主英雄与队友施放最契合职业的附魔");
    balBool("自动镶嵌宝石（主英雄与队友）", bal.heroAiAutoGem, "脱战时自动利用背包宝石或前往附魔商人消耗材料，为主英雄与队友带孔装备镶嵌最契合职业的宝石");
    balBool("自动学习并铭刻雕文/符文（主英雄与队友）", bal.heroAiAutoGlyph, "自动学习本职业全部雕文并为已解锁的主/次雕文槽铭刻最优雕文，同时使用背包里的符文学习道具");
    balBool("自动学习/购买/使用坐骑（主英雄与队友）", bal.heroAiAutoMount, "金币足够且等级声望达标时自动去友好商店购买坐骑缰绳、使用背包坐骑物品解锁，并在长途移动脱战时召唤最快坐骑");

    ImGui::Separator();
    auto balFloat = [&](const char* lbl, float& field, float lo, float hi, const char* fmt, bool isPct = false) {
        static GameBalanceConfig dragBefore;
        static ImGuiID dragItem = 0;
        GameBalanceConfig frameBefore = bal;
        float uiVal = isPct ? field * 100.0f : field;
        if (ImGui::SliderFloat(lbl, &uiVal, isPct ? lo * 100.0f : lo, isPct ? hi * 100.0f : hi, fmt)) {
            field = isPct ? uiVal * 0.01f : uiVal;
            st.projectDirty = true;
            if (st.pieRunning && st.pieSim) st.pieSim->balanceConfig() = bal;
        }
        TrackImGuiWidgetEdit(dragItem, dragBefore, frameBefore, bal, [&](const GameBalanceConfig& b, const GameBalanceConfig& a) {
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                std::string("调整 ") + lbl,
                [&st, a]() { st.project.balance = a; if (st.pieRunning && st.pieSim) st.pieSim->balanceConfig() = a; st.projectDirty = true; },
                [&st, b]() { st.project.balance = b; if (st.pieRunning && st.pieSim) st.pieSim->balanceConfig() = b; st.projectDirty = true; }
            ));
        });
    };

    balFloat("喝血药血线", bal.heroAiHealPotionHpRatio, 0.10f, 0.90f, "%.0f%%", true);
    balFloat("喝蓝药蓝线", bal.heroAiManaPotionRatio, 0.10f, 0.85f, "%.0f%%", true);
    balFloat("拾取搜索半径", bal.heroAiLootSearchRadius, 5.0f, 100.0f, "%.0f m", false);
    balFloat("脱战进副本等待", bal.heroAiDungeonCalmSec, 1.0f, 30.0f, "%.1f 秒", false);

    if (st.pieRunning && st.pieSim) {
        ImGui::Separator();
        bool liveOn = st.pieSim->isHeroAutoAIEnabled(1);
        if (ImGui::Checkbox("试玩实时开关：玩家1英雄自动托管", &liveOn)) {
            st.pieSim->setHeroAutoAI(1, liveOn);
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right: Visual AI Rule Blocks -> Engine.RegisterAI(tag, fn) Generator
    ImGui::BeginChild("VisualAiRuleBuilderPane", ImVec2(0, 0), true);
    ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.36f, 1.0f), "🧩 可视化 AI 行为规则积木 (一键生成 Engine.RegisterAI)");
    ImGui::TextDisabled("无需手写 Lua：选择目标标签并拼装「条件 → 动作」规则，写入 custom.lua 立即生效。");
    ImGui::Separator();

    // Persist visual AI blocks per tag inside MapProject so reopening map.json / .wmap restores the exact rows.
    auto toRuleDef = [](const EditorState::VisualAiRuleRow& r) {
        MapProject::VisualAiRuleRowDef d;
        d.condType = r.condType;
        d.condVal = r.condVal;
        d.actionType = r.actionType;
        d.abilityId = r.abilityId;
        d.takeOver = r.takeOver;
        return d;
    };
    auto storeTagRules = [](MapProject& proj, const std::string& tag,
                            const std::vector<EditorState::VisualAiRuleRow>& rows) {
        if (tag.empty()) return;
        std::vector<MapProject::VisualAiRuleRowDef> defs;
        defs.reserve(rows.size());
        for (const auto& r : rows) {
            MapProject::VisualAiRuleRowDef d;
            d.condType = r.condType;
            d.condVal = r.condVal;
            d.actionType = r.actionType;
            d.abilityId = r.abilityId;
            d.takeOver = r.takeOver;
            defs.push_back(std::move(d));
        }
        for (auto& kv : proj.visualAiRules) {
            if (kv.first == tag) { kv.second = std::move(defs); return; }
        }
        proj.visualAiRules.emplace_back(tag, std::move(defs));
    };
    (void)toRuleDef;

    static std::string s_loadedTag;
    static std::string s_projectSig;
    const std::string projSig = st.project.name + "\n" + st.projectDir.string();
    if (s_projectSig != projSig) {
        s_projectSig = projSig;
        s_loadedTag.clear();
    }

    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputTextWithHint("目标 AI 标签", "hero / boss / monster / 自定义", st.visAiRuleTagBuf, sizeof(st.visAiRuleTagBuf));
    ImGui::SameLine();
    if (ImGui::SmallButton("hero")) std::strncpy(st.visAiRuleTagBuf, "hero", sizeof(st.visAiRuleTagBuf) - 1);
    ImGui::SameLine();
    if (ImGui::SmallButton("companion")) std::strncpy(st.visAiRuleTagBuf, "companion", sizeof(st.visAiRuleTagBuf) - 1);
    ImGui::SameLine();
    if (ImGui::SmallButton("boss")) std::strncpy(st.visAiRuleTagBuf, "boss", sizeof(st.visAiRuleTagBuf) - 1);
    ImGui::SameLine();
    if (ImGui::SmallButton("monster")) std::strncpy(st.visAiRuleTagBuf, "monster", sizeof(st.visAiRuleTagBuf) - 1);

    const std::string currentTag = (st.visAiRuleTagBuf[0] != '\0') ? st.visAiRuleTagBuf : "hero";
    static ImGuiID aiRulesItem = 0;
    static std::vector<EditorState::VisualAiRuleRow> aiRulesBefore;
    if (s_loadedTag != currentTag) {
        if (aiRulesItem != 0) aiRulesItem = 0; // pending widget edit below flushes with its own tag
        if (!s_loadedTag.empty() && !st.visAiRules.empty()) {
            storeTagRules(st.project, s_loadedTag, st.visAiRules);
        }
        s_loadedTag = currentTag;
        bool found = false;
        for (const auto& kv : st.project.visualAiRules) {
            if (kv.first != currentTag) continue;
            found = true;
            st.visAiRules.clear();
            st.visAiRules.reserve(kv.second.size());
            for (const auto& d : kv.second) {
                st.visAiRules.push_back({d.condType, d.condVal, d.actionType, d.abilityId, d.takeOver});
            }
            break;
        }
        if (!found) {
            if (st.visAiRules.empty()) {
                st.visAiRules.push_back({4, 0.0f, 2, "", false});
                st.visAiRules.push_back({2, 12.0f, 1, "", false});
            }
            storeTagRules(st.project, currentTag, st.visAiRules);
            st.projectDirty = true;
        }
    }

    if (st.visAiRules.empty()) {
        st.visAiRules.push_back({4, 0.0f, 2, "", false});
        st.visAiRules.push_back({2, 12.0f, 1, "", false});
        storeTagRules(st.project, currentTag, st.visAiRules);
        st.projectDirty = true;
    }

    auto abilities = st.project.objectDb.listByKind("ability");
    static const char* kCondNames[] = {"血量低于 (%)", "蓝量高于 (%)", "目标距离 ≤ (m)", "周围敌人数 ≥", "始终触发"};
    static const char* kActNames[]  = {"施放指定技能", "自动施放可用技能", "英雄自动杂务(加点/换装/用药)", "攻击最近敌人"};

    const auto aiRulesFrameBefore = st.visAiRules;
    auto commitAiRules = [&](const std::vector<EditorState::VisualAiRuleRow>& before,
                             const std::vector<EditorState::VisualAiRuleRow>& after, const char* label) {
        const std::string tag = s_loadedTag.empty() ? currentTag : s_loadedTag;
        storeTagRules(st.project, tag, after);
        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
            label,
            [&st, tag, after, storeTagRules]() {
                storeTagRules(st.project, tag, after);
                const std::string cur = st.visAiRuleTagBuf[0] ? st.visAiRuleTagBuf : "hero";
                if (cur == tag) st.visAiRules = after;
                st.projectDirty = true;
            },
            [&st, tag, before, storeTagRules]() {
                storeTagRules(st.project, tag, before);
                const std::string cur = st.visAiRuleTagBuf[0] ? st.visAiRuleTagBuf : "hero";
                if (cur == tag) st.visAiRules = before;
                st.projectDirty = true;
            }));
        st.projectDirty = true;
    };
    auto flushAiRules = [&]() {
        if (aiRulesItem != 0) {
            commitAiRules(aiRulesBefore, aiRulesFrameBefore, "修改可视化 AI 规则");
            aiRulesItem = 0;
        }
    };
    auto trackAiRules = [&](const char* label) {
        TrackImGuiWidgetEdit(aiRulesItem, aiRulesBefore, aiRulesFrameBefore, st.visAiRules,
            [&](const std::vector<EditorState::VisualAiRuleRow>& b, const std::vector<EditorState::VisualAiRuleRow>& a) {
                commitAiRules(b, a, label);
            });
    };

    int delIdx = -1;
    for (int i = 0; i < static_cast<int>(st.visAiRules.size()); ++i) {
        auto& r = st.visAiRules[static_cast<std::size_t>(i)];
        ImGui::PushID(i + 200);
        ImGui::Text("规则 %d:", i + 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("##rc", &r.condType, kCondNames, 5);
        trackAiRules("修改可视化 AI 规则条件");
        if (r.condType != 4) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(62.0f);
            ImGui::DragFloat("##rv", &r.condVal, 1.0f, 1.0f, 100.0f, "%.0f");
            trackAiRules("修改可视化 AI 规则阈值");
        }
        ImGui::SameLine();
        ImGui::TextDisabled("→");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(145.0f);
        ImGui::Combo("##ra", &r.actionType, kActNames, 4);
        trackAiRules("修改可视化 AI 规则动作");
        if (r.actionType == 0) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(135.0f);
            std::string abL = r.abilityId.empty() ? "<选技能>" : AiDisplayName(st.project.objectDb, r.abilityId);
            if (ImGui::BeginCombo("##rab", abL.c_str())) {
                for (const auto* ab : abilities) {
                    if (ImGui::Selectable((AiDisplayName(st.project.objectDb, ab->id) + "##" + ab->id).c_str(), r.abilityId == ab->id)) {
                        r.abilityId = ab->id;
                    }
                }
                ImGui::EndCombo();
            }
            trackAiRules("修改可视化 AI 规则技能");
        }
        ImGui::SameLine();
        ImGui::Checkbox("接管", &r.takeOver);
        trackAiRules("修改可视化 AI 规则接管");
        HelpTooltip("勾选后命中此规则返回 true，跳过后续内置默认 AI");
        ImGui::SameLine();
        if (ImGui::SmallButton("×")) delIdx = i;
        ImGui::PopID();
    }
    if (delIdx >= 0) {
        flushAiRules();
        const auto before = st.visAiRules;
        st.visAiRules.erase(st.visAiRules.begin() + delIdx);
        commitAiRules(before, st.visAiRules, "删除可视化 AI 规则");
    }

    if (ImGui::SmallButton("+ 添加规则")) {
        flushAiRules();
        const auto before = st.visAiRules;
        st.visAiRules.push_back({0, 45.0f, 1, "", false});
        commitAiRules(before, st.visAiRules, "添加可视化 AI 规则");
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.30f, 1.0f));
    if (ImGui::SmallButton("⚡ 生成并写入 custom.lua")) {
        if (aiRulesItem != 0) {
            commitAiRules(aiRulesBefore, aiRulesFrameBefore, "修改可视化 AI 规则");
            aiRulesItem = 0;
        }
        const std::string tag = currentTag;
        storeTagRules(st.project, tag, st.visAiRules);
        s_loadedTag = tag;
        const std::string block = GenerateVisualAiLuaBlock(tag, st.visAiRules);
        const std::string beginMark = "-- [VisualAI:BEGIN " + tag + "]";
        const std::string endMark = "-- [VisualAI:END " + tag + "]\n";
        std::string cur = st.project.customLua;
        auto bpos = cur.find(beginMark);
        auto epos = (bpos != std::string::npos) ? cur.find(endMark, bpos) : std::string::npos;
        if (bpos != std::string::npos && epos != std::string::npos) {
            cur.replace(bpos, (epos + endMark.size()) - bpos, block);
        } else {
            if (!cur.empty() && cur.back() != '\n') cur += "\n";
            if (!cur.empty()) cur += "\n";
            cur += block;
        }
        std::string oldLua = st.project.customLua;
        const auto rulesSnapshot = st.visAiRules;
        auto prevVisualRules = st.project.visualAiRules;
        storeTagRules(st.project, tag, rulesSnapshot);
        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
            "生成可视化 AI 规则 (" + tag + ")",
            [&st, cur, tag, rulesSnapshot, storeTagRules]() {
                st.visAiRules = rulesSnapshot;
                storeTagRules(st.project, tag, rulesSnapshot);
                st.project.customLua = cur;
                std::strncpy(st.mapScriptBuf, cur.c_str(), sizeof(st.mapScriptBuf) - 1);
                st.mapScriptBuf[sizeof(st.mapScriptBuf) - 1] = '\0';
                LuaSandboxVM::CheckSyntax(st.project.customLua, "custom.lua", &st.luaSyntaxErrLine, &st.luaSyntaxErrMsg);
                st.projectDirty = true;
            },
            [&st, oldLua, prevVisualRules]() {
                st.project.customLua = oldLua;
                st.project.visualAiRules = prevVisualRules;
                for (const auto& kv : prevVisualRules) {
                    if (kv.first == st.visAiRuleTagBuf) {
                        st.visAiRules.clear();
                        for (const auto& d : kv.second)
                            st.visAiRules.push_back({d.condType, d.condVal, d.actionType, d.abilityId, d.takeOver});
                        break;
                    }
                }
                std::strncpy(st.mapScriptBuf, oldLua.c_str(), sizeof(st.mapScriptBuf) - 1);
                st.mapScriptBuf[sizeof(st.mapScriptBuf) - 1] = '\0';
                LuaSandboxVM::CheckSyntax(st.project.customLua, "custom.lua", &st.luaSyntaxErrLine, &st.luaSyntaxErrMsg);
                st.projectDirty = true;
            }
        ));
        st.visStatusMsg = "已将可视化 AI 规则 [" + tag + "] 写入 custom.lua（支持 Ctrl+Z 撤销）";
    }
    ImGui::PopStyleColor();

    ImGui::Separator();
    ImGui::TextDisabled("实时 Lua 预览:");
    const std::string previewTag = (st.visAiRuleTagBuf[0] != '\0') ? st.visAiRuleTagBuf : "hero";
    const std::string previewCode = GenerateVisualAiLuaBlock(previewTag, st.visAiRules);
    ImGui::BeginChild("AiLuaPreviewBox", ImVec2(0, 0), true);
    ImGui::TextUnformatted(previewCode.c_str());
    ImGui::EndChild();
    ImGui::EndChild();
}

// ===========================================================================
// Sub-tab C: Computer Player RTS AI Overview & Composition Bar
// ===========================================================================

void DrawComputerAiSubTab(EditorState& st) {
    if (ImGui::SmallButton("+ 新建电脑玩家 AI")) {
        auto before = st.project.aiPlayers;
        AiPlayerDef ai;
        ai.player = static_cast<int32_t>(st.project.aiPlayers.size()) + 2;
        ai.trainOrder = {"unit.base.melee", "unit.base.ranged"};
        st.project.aiPlayers.push_back(std::move(ai));
        auto after = st.project.aiPlayers;
        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
            "新建电脑玩家 AI",
            [&st, after]() { st.project.aiPlayers = after; st.projectDirty = true; },
            [&st, before]() { st.project.aiPlayers = before; st.projectDirty = true; }
        ));
        st.projectDirty = true;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("开启 3D 视口「玩法路线」开关后，将在场景中绘制各电脑玩家出生点 → 进攻集结目标的紫色箭头。");
    ImGui::Separator();

    if (st.project.aiPlayers.empty()) {
        ImGui::TextDisabled("当前地图尚未配置电脑玩家运营 AI。");
        return;
    }

    static constexpr ImU32 kCompPalette[] = {
        IM_COL32(72, 168, 255, 235), IM_COL32(255, 132, 72, 235), IM_COL32(104, 224, 128, 235),
        IM_COL32(198, 118, 255, 235), IM_COL32(255, 212, 76, 235), IM_COL32(76, 228, 215, 235)
    };
    static const char* kDiffNames[] = {"简单", "普通", "困难"};

    for (int i = 0; i < static_cast<int>(st.project.aiPlayers.size()); ++i) {
        auto& ai = st.project.aiPlayers[static_cast<std::size_t>(i)];
        const auto aiBefore = st.project.aiPlayers;
        bool aiChanged = false;
        auto commitAi = [&](const char* label) {
            const auto after = st.project.aiPlayers;
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                label,
                [&st, after]() { st.project.aiPlayers = after; st.projectDirty = true; },
                [&st, aiBefore]() { st.project.aiPlayers = aiBefore; st.projectDirty = true; }));
            st.projectDirty = true;
        };
        ImGui::PushID(i + 700);
        ImGui::BeginChild(("AiPlayerCard_" + std::to_string(i)).c_str(), ImVec2(0, 148.0f), true);
        if (ImGui::Checkbox(std::format("玩家 P{} AI 启用", ai.player).c_str(), &ai.enabled)) aiChanged = true;
        ImGui::SameLine(0.0f, 12.0f);
        ImGui::SetNextItemWidth(80.0f);
        if (ImGui::Combo("难度", &ai.difficulty, kDiffNames, 3)) aiChanged = true;
        ImGui::SameLine(0.0f, 12.0f);
        ImGui::SetNextItemWidth(140.0f);
        if (ImGui::DragFloat2("进攻目标(X,Y)", &ai.attackTargetPos.x, 0.5f)) aiChanged = true;
        ImGui::SameLine();
        if (ImGui::SmallButton("🎯 聚焦目标点")) {
            st.focusCameraOnWorld(ai.attackTargetPos, 20.0f);
            ImGui::SetWindowFocus(kWinViewport);
        }

        ImGui::SetNextItemWidth(135.0f);
        if (ImGui::SliderFloat("训练间隔(s)", &ai.trainIntervalSec, 1.0f, 30.0f, "%.1f")) aiChanged = true;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(135.0f);
        if (ImGui::SliderFloat("进攻间隔(s)", &ai.attackIntervalSec, 10.0f, 180.0f, "%.0f")) aiChanged = true;
        ImGui::SameLine();
        float retPct = ai.retreatHpPct * 100.0f;
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::SliderFloat("撤退血线", &retPct, 0.0f, 60.0f, "%.0f%%")) {
            ai.retreatHpPct = retPct * 0.01f;
            aiChanged = true;
        }
        if (aiChanged && !ImGui::IsAnyItemActive()) commitAi("修改电脑玩家 AI 参数");

        // Stacked Army Composition Bar
        ImGui::TextDisabled("兵种配比可视化:");
        const float barW = std::max(240.0f, ImGui::GetContentRegionAvail().x);
        const float barH = 22.0f;
        ImVec2 b0 = ImGui::GetCursorScreenPos();
        ImVec2 b1{b0.x + barW, b0.y + barH};
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(b0, b1, IM_COL32(22, 26, 36, 235), 4.0f);
        if (!ai.composition.empty()) {
            float totalW = 0.0f;
            for (const auto& cw : ai.composition) totalW += std::max(0.01f, cw.weight);
            float curX = b0.x;
            for (std::size_t ci = 0; ci < ai.composition.size(); ++ci) {
                const float ratio = std::max(0.01f, ai.composition[ci].weight) / std::max(0.01f, totalW);
                const float segW = barW * ratio;
                ImU32 col = kCompPalette[ci % 6];
                dl->AddRectFilled({curX, b0.y}, {curX + segW, b1.y}, col, 2.0f);
                if (segW > 46.0f) {
                    std::string segTxt = std::format("{} {:.0f}%", AiDisplayName(st.project.objectDb, ai.composition[ci].unit), ratio * 100.0f);
                    dl->AddText({curX + 4.0f, b0.y + 4.0f}, IM_COL32(15, 18, 24, 245), segTxt.c_str());
                }
                curX += segW;
            }
        } else if (!ai.trainOrder.empty()) {
            const float segW = barW / static_cast<float>(ai.trainOrder.size());
            for (std::size_t ci = 0; ci < ai.trainOrder.size(); ++ci) {
                ImU32 col = kCompPalette[ci % 6];
                dl->AddRectFilled({b0.x + segW * ci, b0.y}, {b0.x + segW * (ci + 1), b1.y}, col, 2.0f);
                if (segW > 46.0f) {
                    dl->AddText({b0.x + segW * ci + 4.0f, b0.y + 4.0f}, IM_COL32(15, 18, 24, 245),
                                AiDisplayName(st.project.objectDb, ai.trainOrder[ci]).c_str());
                }
            }
        } else {
            dl->AddText({b0.x + 8.0f, b0.y + 4.0f}, IM_COL32(160, 168, 180, 180), "尚未配置训练队列或兵种配比");
        }
        dl->AddRect(b0, b1, IM_COL32(120, 145, 180, 185), 4.0f);
        ImGui::Dummy({barW, barH + 4.0f});
        ImGui::EndChild();
        ImGui::PopID();
    }
}

} // namespace

void DrawAiBehaviorVisualTab(EditorState& st) {
    if (ImGui::BeginTabBar("AiBehaviorSubTabs")) {
        if (ImGui::BeginTabItem("👾 怪物与 Boss AI 状态机")) {
            DrawMonsterAiSubTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("🦸 英雄自动 AI 与规则积木")) {
            DrawHeroAiAndRulesSubTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("🏰 电脑玩家 RTS 运营 AI")) {
            DrawComputerAiSubTab(st);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

} // namespace wce::editor
