#include "WowUi/WowProgressionWindows.hpp"

#include <imgui.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wce {
namespace {

void PushWowGoldStyle() {
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.064f, 0.056f, 0.050f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.6f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
}

void PopWowGoldStyle() {
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

const char* StandingLabelZh(int32_t standing) {
    return ob::ReputationStandingNameZh(static_cast<ob::ReputationStanding>(standing));
}

const char* RuneTypeLabelZh(std::string_view t) {
    if (t == "offense") return "攻击";
    if (t == "defense") return "防御";
    if (t == "utility") return "辅助";
    if (t == "prismatic") return "棱彩";
    return "通用";
}

const char* GlyphTypeLabelZh(std::string_view t) {
    return t == "minor" ? "次级" : "主";
}

std::string LookupString(const BakedObjectDB& db, const std::string& key, const std::string& fallback) {
    const std::string s = db.stringTable().lookup(key);
    return (s.empty() || s == key) ? fallback : s;
}

uint64_t UiTex(SceneRenderer& renderer, const std::string& path) {
    return path.empty() ? uint64_t{0} : static_cast<uint64_t>(renderer.getHdUiTexture(path));
}

std::string MapFind(const std::unordered_map<std::string, std::string>& m, const std::string& key) {
    auto it = m.find(key);
    return it == m.end() ? std::string{} : it->second;
}

std::string GlyphUniqueIconPath(const std::string& glyphId) {
    std::string tail = glyphId;
    if (tail.rfind("glyph.", 0) == 0) tail = tail.substr(6);
    for (char& c : tail) { if (c == '.') c = '_'; }
    return tail.empty() ? std::string{} : ("ui/icons/glyphs/g_" + tail + ".png");
}

uint64_t GlyphIconTex(SceneRenderer& renderer, const std::string& glyphId, const std::string& fallbackPath) {
    if (!glyphId.empty()) {
        uint64_t t = UiTex(renderer, GlyphUniqueIconPath(glyphId));
        if (t) return t;
    }
    return UiTex(renderer, fallbackPath);
}

// Draws an icon (or tinted fallback box) at the current cursor position with a crisp frame border.
void DrawIconAtCursor(ImDrawList* dl, uint64_t tex, float sz, ImU32 fallbackCol, ImU32 borderCol, bool dimmed = false) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    if (tex) {
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(sz, sz));
    } else {
        dl->AddRectFilled(p, ImVec2(p.x + sz, p.y + sz), fallbackCol, 4.0f);
        ImGui::Dummy(ImVec2(sz, sz));
    }
    if (dimmed) dl->AddRectFilled(p, ImVec2(p.x + sz, p.y + sz), IM_COL32(8, 8, 14, 130), 4.0f);
    dl->AddRect(p, ImVec2(p.x + sz, p.y + sz), borderCol, 4.0f, 0, 1.3f);
}

std::string FactionCrestPath(const std::string& factionId) {
    const auto pos = factionId.find_last_of('.');
    const std::string tail = (pos == std::string::npos) ? factionId : factionId.substr(pos + 1);
    return tail.empty() ? std::string{} : ("ui/icons/factions/" + tail + ".png");
}

std::string MountIconPath(const std::string& modelKind) {
    return modelKind.empty() ? std::string{} : ("ui/icons/mounts/" + modelKind + ".png");
}

std::string MountThumbPath(const std::string& modelKind) {
    return modelKind.empty() ? std::string{} : ("previews/thumbs/" + modelKind + ".png");
}

ImU32 RuneAccentU32(std::string_view t, int a = 235) {
    if (t == "offense") return IM_COL32(210, 82, 68, a);
    if (t == "defense") return IM_COL32(82, 142, 226, a);
    if (t == "utility") return IM_COL32(82, 192, 116, a);
    if (t == "prismatic") return IM_COL32(190, 120, 248, a);
    return IM_COL32(176, 152, 110, a);
}

} // namespace

// ============================================================================
// [U] 声望窗口
// ============================================================================
void DrawWowReputationWindow(bool* pOpen,
                             WowProgressionWindowState& state,
                             SimWorld& sim,
                             SceneRenderer& renderer,
                             AudioEngine& audio,
                             float animTimeSec) {
    (void)audio;
    (void)animTimeSec;
    if (!pOpen || !*pOpen) return;

    ImGui::SetNextWindowSize(ImVec2(760.0f, 620.0f), ImGuiCond_FirstUseEver);
    PushWowGoldStyle();
    if (!ImGui::Begin("声望 [U]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        PopWowGoldStyle();
        return;
    }

    const ReputationView view = sim.inspectReputation(state.player);
    ImGui::TextColored(ImVec4(0.98f, 0.84f, 0.42f, 1.0f), "玩家 %d 的阵营声望", view.player);
    ImGui::SameLine();
    ImGui::TextDisabled("(仇恨至崇拜 8 阶 · 声望折扣最高 20%%)");
    ImGui::Separator();

    if (view.factions.empty()) {
        ImGui::TextDisabled("尚未配置任何声望阵营（在物编中创建 faction 对象）。");
    }

    std::string lastGroup;
    for (const auto& f : view.factions) {
        if (f.group != lastGroup) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.75f, 0.68f, 0.50f, 1.0f), "--- %s ---", f.group.empty() ? "其它" : f.group.c_str());
            lastGroup = f.group;
        }
        ImGui::PushID(f.factionId.c_str());

        ImVec2 r0 = ImGui::GetCursorScreenPos();
        const float rw = std::max(240.0f, ImGui::GetContentRegionAvail().x);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        ImVec4 standCol(0.62f, 0.62f, 0.62f, 1.0f);
        switch (f.standing) {
            case 0: standCol = ImVec4(0.86f, 0.22f, 0.18f, 1.0f); break;
            case 1: standCol = ImVec4(0.92f, 0.36f, 0.20f, 1.0f); break;
            case 2: standCol = ImVec4(0.86f, 0.60f, 0.26f, 1.0f); break;
            case 3: standCol = ImVec4(0.88f, 0.88f, 0.88f, 1.0f); break;
            case 4: standCol = ImVec4(0.42f, 0.86f, 0.38f, 1.0f); break;
            case 5: standCol = ImVec4(0.32f, 0.78f, 0.52f, 1.0f); break;
            case 6: standCol = ImVec4(0.36f, 0.66f, 0.98f, 1.0f); break;
            case 7: standCol = ImVec4(0.78f, 0.52f, 1.00f, 1.0f); break;
            default: break;
        }

        float frac = 1.0f;
        if (!f.isMaxTier) {
            const int32_t span = std::max(1, f.tierCeil - f.tierFloor);
            frac = static_cast<float>(f.value - f.tierFloor) / static_cast<float>(span);
            frac = std::clamp(frac, 0.0f, 1.0f);
        }
        char overlay[128];
        std::snprintf(overlay, sizeof(overlay), "%s   第 %d 阶（每阶满 3000 声望）",
                      StandingLabelZh(f.standing), f.standing);

        const ImU32 standU32 = IM_COL32(static_cast<int>(standCol.x * 255.0f), static_cast<int>(standCol.y * 255.0f),
                                        static_cast<int>(standCol.z * 255.0f), 215);
        uint64_t crestTex = UiTex(renderer, FactionCrestPath(f.factionId));
        if (!crestTex) crestTex = UiTex(renderer, f.icon);
        ImGui::SetCursorScreenPos({r0.x + 10.0f, r0.y + 12.0f});
        DrawIconAtCursor(dl, crestTex, 56.0f,
                         IM_COL32(static_cast<int>(f.color.r * 255.0f), static_cast<int>(f.color.g * 255.0f),
                                  static_cast<int>(f.color.b * 255.0f), 220),
                         standU32);

        ImGui::SetCursorScreenPos({r0.x + 78.0f, r0.y + 9.0f});
        ImGui::BeginGroup();
        ImGui::TextColored(standCol, "%s", f.displayName.c_str());
        ImGui::SameLine();
        ImGui::TextColored(standCol, "[%s]", StandingLabelZh(f.standing));
        ImGui::SameLine();
        if (f.isMaxTier) {
            ImGui::TextColored(ImVec4(0.78f, 0.52f, 1.0f, 1.0f), "  声望 %d / 已满级", f.value);
        } else {
            ImGui::Text("  声望 %d / %d", f.value, f.tierCeil);
        }
        ImGui::SameLine();
        if (f.discountPct > 0.5f) {
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "  商店折扣 -%.0f%%", f.discountPct);
        } else {
            ImGui::TextDisabled("  商店折扣 0%%");
        }
        ImGui::ProgressBar(frac, ImVec2(std::max(120.0f, rw - 92.0f), 18.0f), overlay);
        if (!f.desc.empty()) {
            ImGui::TextWrapped("%s", f.desc.c_str());
        }
        ImGui::EndGroup();

        const float groupBottom = ImGui::GetItemRectMax().y;
        const float bottomY = std::max(groupBottom, r0.y + 78.0f) + 6.0f;
        dl->AddRectFilled({r0.x, r0.y + 4.0f}, {r0.x + 4.0f, bottomY - 4.0f}, standU32, 2.0f);
        dl->AddRect(r0, ImVec2(r0.x + rw, bottomY),
                    IM_COL32(static_cast<int>(standCol.x * 255.0f), static_cast<int>(standCol.y * 255.0f),
                             static_cast<int>(standCol.z * 255.0f), 105), 5.0f, 0, 1.1f);
        ImGui::SetCursorScreenPos({r0.x, bottomY + 4.0f});
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        ImGui::PopID();
    }

    ImGui::Separator();
    ImGui::TextDisabled("提示：击杀带声望标记的怪物 / 完成任务 / 通关副本与大秘境 / 触发器 AddReputation 都会改变声望。");
    ImGui::End();
    PopWowGoldStyle();
}

// ============================================================================
// [Y] 坐骑收藏窗口
// ============================================================================
void DrawWowMountCollectionWindow(bool* pOpen,
                                  WowProgressionWindowState& state,
                                  EntityHandle heroHandle,
                                  SimWorld& sim,
                                  SceneRenderer& renderer,
                                  AudioEngine& audio,
                                  float animTimeSec) {
    (void)animTimeSec;
    if (!pOpen || !*pOpen) return;

    EntityHandle hero = heroHandle.valid() ? heroHandle : sim.getMainHero(state.player);

    ImGui::SetNextWindowSize(ImVec2(900.0f, 680.0f), ImGuiCond_FirstUseEver);
    PushWowGoldStyle();
    if (!ImGui::Begin("坐骑收藏 [Y]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        PopWowGoldStyle();
        return;
    }

    const MountCollectionView mc = sim.inspectMountCollection(state.player);
    if (mc.isMounted) {
        ImGui::TextColored(ImVec4(0.42f, 0.86f, 0.38f, 1.0f), "● 正在骑乘中");
    } else if (mc.castTotalTicks > 0 && mc.castRemainTicks > 0) {
        const float frac = 1.0f - static_cast<float>(mc.castRemainTicks) / static_cast<float>(std::max(1, mc.castTotalTicks));
        char ov[96];
        std::snprintf(ov, sizeof(ov), "召唤中… %.1f 秒", mc.castRemainSec);
        ImGui::TextColored(ImVec4(0.98f, 0.84f, 0.42f, 1.0f), "召唤坐骑");
        ImGui::SameLine();
        ImGui::ProgressBar(std::clamp(frac, 0.0f, 1.0f), ImVec2(220.0f, 16.0f), ov);
    } else {
        ImGui::TextDisabled("○ 当前未骑乘");
    }
    ImGui::SameLine();
    ImGui::Text("已解锁 %d / %d", [&] {
        int n = 0;
        for (const auto& m : mc.mounts) if (m.unlocked) ++n;
        return n;
    }(), static_cast<int>(mc.mounts.size()));
    if (!mc.selectedMountId.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("  默认坐骑: %s", mc.selectedMountId.c_str());
    }
    ImGui::Separator();

    if (mc.mounts.empty()) {
        ImGui::TextDisabled("尚未配置任何坐骑（在物编中创建 mount 对象）。");
    }

    for (const auto& m : mc.mounts) {
        ImGui::PushID(m.mountId.c_str());
        const bool canSummon = m.unlocked && m.eligibleLevel && m.eligibleReputation && hero.valid();
        const ImVec4 titleCol = m.unlocked ? ImVec4(0.96f, 0.84f, 0.46f, 1.0f) : ImVec4(0.62f, 0.60f, 0.56f, 1.0f);
        ImVec2 r0 = ImGui::GetCursorScreenPos();
        const float rw = std::max(320.0f, ImGui::GetContentRegionAvail().x);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        uint64_t mIcon = UiTex(renderer, MountIconPath(m.modelKind));
        if (!mIcon) mIcon = UiTex(renderer, m.icon);
        const ImU32 mBorder = m.unlocked ? IM_COL32(214, 172, 76, 225) : IM_COL32(110, 108, 116, 190);
        ImGui::SetCursorScreenPos({r0.x + 10.0f, r0.y + 10.0f});
        DrawIconAtCursor(dl, mIcon, 68.0f, IM_COL32(64, 50, 38, 230), mBorder, !m.unlocked);

        uint64_t pvTex = UiTex(renderer, MountThumbPath(m.modelKind));
        if (!pvTex) pvTex = mIcon;
        const float pvSize = 124.0f;
        float pvBottom = r0.y + 10.0f;
        if (pvTex) {
            const float pvX = r0.x + rw - 14.0f - pvSize;
            const float pvY = r0.y + 10.0f;
            ImGui::SetCursorScreenPos({pvX, pvY});
            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(pvTex)), ImVec2(pvSize, pvSize));
            dl->AddRect({pvX, pvY}, {pvX + pvSize, pvY + pvSize}, mBorder, 4.0f, 0, 1.3f);
            pvBottom = pvY + pvSize;
        }

        ImGui::SetCursorScreenPos({r0.x + 90.0f, r0.y + 9.0f});
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(r0.x + rw - 154.0f);
        ImGui::TextColored(titleCol, "%s", m.displayName.c_str());
        ImGui::SameLine();
        if (m.active) ImGui::TextColored(ImVec4(0.42f, 0.86f, 0.38f, 1.0f), "[骑乘中]");
        else if (m.unlocked) ImGui::TextColored(ImVec4(0.42f, 0.86f, 0.38f, 1.0f), "[已解锁]");
        else ImGui::TextDisabled("[未解锁]");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.52f, 0.80f, 0.98f, 1.0f), "  速度 +%.0f%%", m.speedPct * 100.0f);

        if (!m.desc.empty()) ImGui::TextWrapped("%s", m.desc.c_str());

        std::string req = "  需求: Lv." + std::to_string(m.levelRequired);
        if (!m.reqFaction.empty()) {
            req += " · " + (m.reqFactionName.empty() ? m.reqFaction : m.reqFactionName);
            if (m.reqStandingMin >= 0) {
                req += " " + std::string(StandingLabelZh(m.reqStandingMin));
            }
        }
        req += " · 施法 " + std::to_string(static_cast<int>(m.castTimeSec * 10.0f + 0.5f) / 10) + "s";
        ImGui::TextDisabled("%s", req.c_str());
        if (!m.eligibleLevel) ImGui::TextColored(ImVec4(0.92f, 0.42f, 0.32f, 1.0f), "  英雄等级不足");
        if (!m.eligibleReputation) ImGui::TextColored(ImVec4(0.92f, 0.42f, 0.32f, 1.0f), "  声望未达到要求");
        if (!m.unlocked) ImGui::TextColored(ImVec4(0.68f, 0.64f, 0.56f, 1.0f), "  尚未学会：使用对应的坐骑缰绳物品或由 NPC/触发器解锁");

        ImGui::BeginDisabled(!canSummon);
        if (ImGui::Button(m.active ? "收起坐骑" : "召唤坐骑")) {
            if (sim.toggleMount(hero, m.mountId)) audio.playSfx("sfx.click", 0.7f);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (m.unlocked) {
            ImGui::TextDisabled("按 G 可直接切换默认坐骑");
        }
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();

        const float groupBottom = ImGui::GetItemRectMax().y;
        const float bottomY = std::max({groupBottom, pvBottom, r0.y + 86.0f}) + 6.0f;
        const ImU32 accent = m.active ? IM_COL32(110, 230, 110, 230)
                                      : (m.unlocked ? IM_COL32(228, 186, 78, 230) : IM_COL32(105, 100, 112, 180));
        dl->AddRectFilled({r0.x, r0.y + 4.0f}, {r0.x + 4.0f, bottomY - 4.0f}, accent, 2.0f);
        dl->AddRect(r0, ImVec2(r0.x + rw, bottomY), accent, 5.0f, 0, 1.1f);
        ImGui::SetCursorScreenPos({r0.x, bottomY + 6.0f});
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        ImGui::PopID();
    }

    ImGui::End();
    PopWowGoldStyle();
}

// ============================================================================
// [O] 雕文与符文窗口
// ============================================================================
void DrawWowGlyphRuneWindow(bool* pOpen,
                            WowProgressionWindowState& state,
                            EntityHandle heroHandle,
                            SimWorld& sim,
                            SceneRenderer& renderer,
                            AudioEngine& audio,
                            float animTimeSec) {
    (void)animTimeSec;
    if (!pOpen || !*pOpen) return;

    EntityHandle hero = heroHandle.valid() ? heroHandle : sim.getMainHero(state.player);

    ImGui::SetNextWindowSize(ImVec2(900.0f, 700.0f), ImGuiCond_FirstUseEver);
    PushWowGoldStyle();
    if (!ImGui::Begin("雕文与符文 [O]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        PopWowGoldStyle();
        return;
    }

    if (!hero.valid()) {
        ImGui::TextDisabled("没有可用的英雄单位。");
        ImGui::End();
        PopWowGoldStyle();
        return;
    }

    const GlyphView gv = sim.inspectGlyphs(hero);
    const RuneView rv = sim.inspectRunes(hero);
    std::unordered_map<std::string, std::string> glyphIconById;
    for (const auto& gp : sim.objectDB().glyphs()) glyphIconById.emplace(gp.idStr, gp.icon);
    std::unordered_map<std::string, std::string> runeIconById;
    for (const auto& rp : sim.objectDB().runes()) runeIconById.emplace(rp.idStr, rp.icon);
    ImGui::TextColored(ImVec4(0.98f, 0.84f, 0.42f, 1.0f), "英雄等级 Lv.%d", gv.heroLevel);
    ImGui::Separator();

    if (ImGui::BeginTabBar("##prog_tabs")) {
        // One-shot external sync: apply state.glyphRuneTab only when caller changed it; never fight mouse clicks.
        static int s_appliedGlyphRuneTab = 0;
        const int externalTarget = (state.glyphRuneTab != s_appliedGlyphRuneTab) ? state.glyphRuneTab : -1;
        const ImGuiTabItemFlags glyphTabFlags = (externalTarget == 0) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        const ImGuiTabItemFlags runeTabFlags = (externalTarget == 1) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        if (ImGui::BeginTabItem("雕文（3 主 + 3 次）##tab_glyph", nullptr, glyphTabFlags)) {
            state.glyphRuneTab = 0;

            // ---- 6 glyph slots ----
            ImGui::TextColored(ImVec4(0.86f, 0.76f, 0.52f, 1.0f), "雕文槽位");
            int majorOrd = 0, minorOrd = 0;
            for (const auto& s : gv.slots) {
                ImGui::PushID(s.slotIndex);
                const int ord = s.major ? ++majorOrd : ++minorOrd;
                const ImU32 frameCol = s.major ? IM_COL32(222, 174, 74, 220) : IM_COL32(118, 168, 232, 210);
                const uint64_t ic = s.glyphId.empty() ? 0 : GlyphIconTex(renderer, s.glyphId, MapFind(glyphIconById, s.glyphId));
                ImGui::BeginGroup();
                DrawIconAtCursor(ImGui::GetWindowDrawList(), ic, 44.0f, IM_COL32(22, 20, 30, 235), frameCol, !s.unlocked);
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::BeginGroup();
                ImGui::TextColored(s.major ? ImVec4(0.96f, 0.72f, 0.36f, 1.0f) : ImVec4(0.62f, 0.82f, 0.98f, 1.0f),
                                   "%s雕文槽 %d", s.major ? "主" : "次级", ord);
                ImGui::SameLine();
                if (!s.unlocked) {
                    ImGui::TextDisabled("  Lv.%d 解锁", s.unlockLevel);
                } else if (s.glyphId.empty()) {
                    ImGui::TextDisabled("  （空槽）");
                } else {
                    ImGui::Text("  %s", s.displayName.c_str());
                    ImGui::SameLine();
                    if (ImGui::SmallButton("取下")) {
                        if (sim.clearGlyph(hero, s.slotIndex)) audio.playSfx("sfx.click", 0.65f);
                    }
                }
                ImGui::EndGroup();
                ImGui::EndGroup();
                ImGui::Spacing();
                ImGui::PopID();
            }
            ImGui::Separator();

            // ---- learned glyphs ----
            ImGui::TextColored(ImVec4(0.86f, 0.76f, 0.52f, 1.0f), "已学雕文");
            if (gv.knownGlyphs.empty()) {
                ImGui::TextDisabled("尚未学会任何雕文：使用雕文卷轴物品或在下方「全部雕文」中学习。");
            }
            for (const auto& g : gv.knownGlyphs) {
                ImGui::PushID(g.glyphId.c_str());
                ImGui::BeginGroup();
                DrawIconAtCursor(ImGui::GetWindowDrawList(), GlyphIconTex(renderer, g.glyphId, MapFind(glyphIconById, g.glyphId)),
                                 42.0f, IM_COL32(42, 34, 56, 235), IM_COL32(190, 152, 78, 200));
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::BeginGroup();
                ImGui::TextColored(ImVec4(0.96f, 0.84f, 0.46f, 1.0f), "%s", g.displayName.c_str());
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.62f, 0.82f, 0.98f, 1.0f), "[%s雕文]", GlyphTypeLabelZh(g.glyphType));
                if (!g.eligibleLevel) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.92f, 0.42f, 0.32f, 1.0f), "  需要等级 Lv.%d", g.reqHeroLevel);
                }
                if (!g.eligibleClass) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.92f, 0.42f, 0.32f, 1.0f), "  职业不符");
                }
                if (g.inscribed) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.42f, 0.86f, 0.38f, 1.0f), "  已铭刻");
                }
                if (!g.desc.empty()) ImGui::TextWrapped("%s", g.desc.c_str());
                if (!g.enhanceAbilityName.empty()) ImGui::TextDisabled("  强化技能: %s", g.enhanceAbilityName.c_str());
                if (!g.unlockAbilityName.empty()) ImGui::TextDisabled("  铭刻期间解锁技能: %s", g.unlockAbilityName.c_str());

                if (!g.inscribed && g.eligibleLevel && g.eligibleClass) {
                    ImGui::SameLine();
                    int slotOrd = 0;
                    bool triedAny = false;
                    for (const auto& s : gv.slots) {
                        if (!s.unlocked || s.major != (g.glyphType != "minor")) continue;
                        ++slotOrd;
                        ImGui::PushID(s.slotIndex + 100);
                        const bool replace = !s.glyphId.empty();
                        const std::string label = std::string("铭刻") + (replace ? "（替换）" : "") + "##sl" + std::to_string(s.slotIndex);
                        if (ImGui::SmallButton(label.c_str())) {
                            if (sim.inscribeGlyph(hero, s.slotIndex, g.glyphId)) audio.playSfx("sfx.levelup", 0.6f);
                            triedAny = true;
                        }
                        ImGui::PopID();
                    }
                    (void)slotOrd;
                    (void)triedAny;
                    ImGui::NewLine();
                }
                ImGui::EndGroup();
                ImGui::EndGroup();
                ImGui::Separator();
                ImGui::PopID();
            }

            // ---- all glyph prototypes (learn) ----
            ImGui::TextColored(ImVec4(0.86f, 0.76f, 0.52f, 1.0f), "全部雕文（可学习）");
            const auto& allGlyphs = sim.objectDB().glyphs();
            for (const auto& gp : allGlyphs) {
                const bool learned = std::any_of(gv.knownGlyphs.begin(), gv.knownGlyphs.end(),
                                                 [&](const GlyphLearnEntryView& e) { return e.glyphId == gp.idStr; });
                ImGui::PushID(gp.idStr.c_str());
                ImGui::BeginGroup();
                DrawIconAtCursor(ImGui::GetWindowDrawList(), GlyphIconTex(renderer, gp.idStr, gp.icon), 30.0f,
                                 IM_COL32(40, 32, 52, 235), IM_COL32(150, 124, 72, 170));
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::BeginGroup();
                ImGui::Text("%s", LookupString(sim.objectDB(), gp.nameKey, gp.idStr).c_str());
                ImGui::SameLine();
                const std::string classTag = gp.classRestriction.empty() ? std::string() : (" · " + gp.classRestriction);
                ImGui::TextDisabled("  [%s雕文] %s · Lv.%d%s", GlyphTypeLabelZh(gp.glyphType), gp.idStr.c_str(),
                                    gp.reqHeroLevel, classTag.c_str());
                ImGui::SameLine();
                if (learned) {
                    ImGui::TextColored(ImVec4(0.42f, 0.86f, 0.38f, 1.0f), "  已学会");
                } else if (ImGui::SmallButton("学习")) {
                    if (sim.learnGlyph(hero, gp.idStr)) audio.playSfx("sfx.click", 0.7f);
                }
                ImGui::EndGroup();
                ImGui::EndGroup();
                ImGui::PopID();
            }

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("符文镶嵌（装备孔）##tab_rune", nullptr, runeTabFlags)) {
            state.glyphRuneTab = 1;

            // Auto-select first equipment slot with sockets if selection is stale.
            bool selValid = false;
            for (const auto& es : rv.equipSlots) {
                if (es.occupied && es.socketCount > 0 && es.equipSlotIdx == state.selectedEquipSlot) selValid = true;
            }
            if (!selValid) {
                state.selectedEquipSlot = -1;
                for (const auto& es : rv.equipSlots) {
                    if (es.occupied && es.socketCount > 0) { state.selectedEquipSlot = es.equipSlotIdx; break; }
                }
            }

            ImGui::TextColored(ImVec4(0.86f, 0.76f, 0.52f, 1.0f), "已穿戴装备与符文孔");
            bool anySocketed = false;
            for (const auto& es : rv.equipSlots) {
                if (!es.occupied || es.socketCount <= 0) continue;
                anySocketed = true;
                ImGui::PushID(es.equipSlotIdx + 300);
                ImGui::BeginGroup();
                uint64_t itemIcon = 0;
                if (!es.itemId.empty()) itemIcon = static_cast<uint64_t>(renderer.getHdItemIconTexture(es.itemId));
                DrawIconAtCursor(ImGui::GetWindowDrawList(), itemIcon, 38.0f, IM_COL32(44, 36, 28, 235),
                                 IM_COL32(190, 150, 72, 200));
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::BeginGroup();
                const bool selected = (es.equipSlotIdx == state.selectedEquipSlot);
                const std::string selLabel = (es.slotLabel.empty() ? std::string("装备槽") : es.slotLabel) + " · " +
                                             es.itemName + " (" + std::to_string(es.socketCount) + " 孔)##eq";
                if (ImGui::Selectable(selLabel.c_str(), selected)) state.selectedEquipSlot = es.equipSlotIdx;
                for (int32_t k = 0; k < es.socketCount && k < static_cast<int>(es.sockets.size()); ++k) {
                    if (k > 0) {
                        if (k % 3 == 0) ImGui::NewLine();
                        else ImGui::SameLine(0.0f, 10.0f);
                    }
                    const auto& sk = es.sockets[static_cast<std::size_t>(k)];
                    const uint64_t rIcon = sk.runeId.empty() ? 0 : UiTex(renderer, MapFind(runeIconById, sk.runeId));
                    DrawIconAtCursor(ImGui::GetWindowDrawList(), rIcon, 24.0f, IM_COL32(24, 20, 34, 235),
                                     RuneAccentU32(sk.runeType, sk.runeId.empty() ? 130 : 205));
                    ImGui::SameLine(0.0f, 4.0f);
                    if (sk.runeId.empty()) {
                        ImGui::TextDisabled("[孔%d 空]", k + 1);
                    } else {
                        ImGui::TextColored(ImVec4(0.78f, 0.62f, 1.0f, 1.0f), "[孔%d %s·%s]", k + 1, sk.displayName.c_str(),
                                           RuneTypeLabelZh(sk.runeType));
                        ImGui::SameLine();
                        ImGui::PushID(k + 50);
                        if (ImGui::SmallButton("取下")) {
                            if (sim.removeRune(hero, es.equipSlotIdx, k)) audio.playSfx("sfx.click", 0.65f);
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndGroup();
                ImGui::EndGroup();
                ImGui::Spacing();
                ImGui::PopID();
            }
            if (!anySocketed) {
                ImGui::TextDisabled("当前装备没有任何符文孔（装备的 rune_sockets 字段决定孔数，如 item.prog.runesmith_blade 有 3 孔）。");
            }
            ImGui::Separator();

            ImGui::TextColored(ImVec4(0.86f, 0.76f, 0.52f, 1.0f), "背包中的符文石");
            if (rv.bagRunes.empty()) {
                ImGui::TextDisabled("背包中没有符文石（使用符文石物品或由商店/触发器获取）。");
            }
            for (const auto& br : rv.bagRunes) {
                ImGui::PushID(br.invSlot + 1000);
                uint64_t rIcon = UiTex(renderer, MapFind(runeIconById, br.runeId));
                if (!rIcon && !br.itemId.empty()) rIcon = static_cast<uint64_t>(renderer.getHdItemIconTexture(br.itemId));
                ImGui::BeginGroup();
                DrawIconAtCursor(ImGui::GetWindowDrawList(), rIcon, 34.0f, IM_COL32(40, 28, 58, 235),
                                 RuneAccentU32(br.runeType));
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::BeginGroup();
                ImGui::TextColored(ImVec4(0.78f, 0.62f, 1.0f, 1.0f), "%s", br.runeName.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("  [%s·T%d] ×%d", RuneTypeLabelZh(br.runeType), br.tier, br.count);
                ImGui::SameLine();
                ImGui::BeginDisabled(state.selectedEquipSlot < 0);
                if (ImGui::SmallButton("镶嵌到所选装备")) {
                    if (sim.socketRune(hero, state.selectedEquipSlot, br.runeId)) audio.playSfx("sfx.levelup", 0.6f);
                }
                ImGui::EndDisabled();
                ImGui::EndGroup();
                ImGui::EndGroup();
                ImGui::Spacing();
                ImGui::PopID();
            }

            ImGui::Separator();
            ImGui::TextDisabled("提示：先选中带孔装备，再点击背包符文石镶嵌；也可前往【附魔商人】[Shift+E] 分解装备获取材料并直接雕琢镶嵌宝石。");
            ImGui::EndTabItem();
        }

        s_appliedGlyphRuneTab = state.glyphRuneTab;
        ImGui::EndTabBar();
    }

    ImGui::End();
    PopWowGoldStyle();
}

} // namespace wce