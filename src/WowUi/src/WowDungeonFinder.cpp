#include "WowUi/WowDungeonFinder.hpp"
#include "WowUi/WowSpellbook.hpp"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <iterator>
#include <string>
#include <vector>

namespace wce {
namespace {

struct DungeonThemeCardMeta {
    DungeonTheme theme;
    const char* nameZh;
    const char* bossNameZh;
    const char* biomeZh;
    const char* portraitKey;
    ImU32 accentU32;
    ImU32 topBg;
    ImU32 botBg;
};

constexpr DungeonThemeCardMeta kThemeCards[kDungeonThemeCount] = {
    {DungeonTheme::ScarletMonastery, "血色修道院", "血色大十字军", "圣堂庭院 · 狂热教徒", "scarlet_commander",
     IM_COL32(236, 92, 74, 255),  IM_COL32(54, 22, 18, 236), IM_COL32(22, 11, 10, 246)},
    {DungeonTheme::MoltenCore,       "熔火之心",   "炎魔拉格纳罗斯", "黑石深渊 · 熔岩裂谷", "ragnaros",
     IM_COL32(255, 136, 46, 255), IM_COL32(58, 26, 12, 236), IM_COL32(24, 12, 8, 246)},
    {DungeonTheme::IcecrownCitadel,  "冰冠堡垒",   "巫妖王阿尔萨斯", "诺森德冰原 · 亡灵天灾", "lich_king",
     IM_COL32(82, 204, 255, 255), IM_COL32(18, 36, 56, 236), IM_COL32(10, 17, 28, 246)},
    {DungeonTheme::Stratholme,       "斯坦索姆",   "恐惧魔王提克迪奥斯", "瘟疫废城 · 亡灵墓穴", "tichondrius",
     IM_COL32(114, 228, 122, 255),IM_COL32(24, 44, 26, 236), IM_COL32(12, 20, 14, 246)},
    {DungeonTheme::BlackTemple,      "黑暗神殿",   "背叛者伊利丹", "外域影月谷 · 邪能军团", "illidan",
     IM_COL32(194, 106, 255, 255),IM_COL32(42, 20, 56, 236), IM_COL32(18, 10, 26, 246)},
    {DungeonTheme::Naxxramas,          "纳克萨玛斯",       "克尔苏加德", "浮空要塞 · 亡灵天灾", "kelthuzad",
     IM_COL32(118, 214, 255, 255), IM_COL32(20, 40, 54, 236), IM_COL32(10, 18, 26, 246)},
    {DungeonTheme::SunwellPlateau,     "太阳之井高地",     "欺诈者基尔加丹", "奎尔丹纳斯 · 邪能圣井", "kiljaeden",
     IM_COL32(248, 113, 113, 255), IM_COL32(58, 20, 20, 236), IM_COL32(24, 10, 10, 246)},
    {DungeonTheme::MountHyjal,         "海加尔山之战",     "阿克蒙德", "海加尔圣山 · 军团先锋", "archimonde",
     IM_COL32(134, 239, 172, 255), IM_COL32(18, 48, 30, 236), IM_COL32(8, 22, 14, 246)},
    {DungeonTheme::BlackwingLair,      "黑翼之巢",         "黑龙奈法利安", "黑石塔上层 · 黑龙军团", "nefarian",
     IM_COL32(251, 146, 60, 255),  IM_COL32(56, 28, 16, 236), IM_COL32(24, 12, 8, 246)},
    {DungeonTheme::OnyxiasLair,        "奥妮克希亚的巢穴", "奥妮克希亚", "尘泥沼泽 · 黑龙巢穴", "onyxia",
     IM_COL32(255, 122, 32, 255),  IM_COL32(62, 24, 10, 236), IM_COL32(26, 10, 6, 246)},
    {DungeonTheme::TempleOfAhnQiraj,   "安其拉神殿",       "克苏恩", "希利苏斯 · 古神神殿", "cthun",
     IM_COL32(196, 72, 255, 255),  IM_COL32(40, 18, 60, 236), IM_COL32(18, 8, 28, 246)},
    {DungeonTheme::TempestKeep,        "风暴要塞",         "凯尔萨斯", "虚空风暴 · 血精灵要塞", "kaelthas",
     IM_COL32(255, 176, 56, 255),  IM_COL32(58, 38, 12, 236), IM_COL32(26, 16, 6, 246)},
    {DungeonTheme::SerpentshrineCavern,"毒蛇神殿",         "瓦斯琪女士", "赞加沼泽 · 纳迦水库", "vashj",
     IM_COL32(64, 232, 206, 255),  IM_COL32(12, 50, 48, 236), IM_COL32(6, 22, 22, 246)},
};

const char* BossProtoIdForTheme(DungeonTheme theme) {
    switch (theme) {
        case DungeonTheme::ScarletMonastery:  return "unit.boss.scarlet_commander";
        case DungeonTheme::MoltenCore:        return "unit.wow.ragnaros";
        case DungeonTheme::IcecrownCitadel:   return "unit.wow.lich_king";
        case DungeonTheme::Stratholme:        return "unit.boss.tichondrius";
        case DungeonTheme::BlackTemple:       return "unit.wow.illidan";
        case DungeonTheme::Naxxramas:         return "unit.boss.kelthuzad";
        case DungeonTheme::SunwellPlateau:    return "unit.boss.kiljaeden";
        case DungeonTheme::MountHyjal:        return "unit.boss.archimonde";
        case DungeonTheme::BlackwingLair:     return "unit.boss.nefarian";
        case DungeonTheme::OnyxiasLair:       return "unit.boss.onyxia";
        case DungeonTheme::TempleOfAhnQiraj:  return "unit.boss.cthun";
        case DungeonTheme::TempestKeep:       return "unit.boss.kaelthas";
        case DungeonTheme::SerpentshrineCavern:return "unit.boss.vashj";
    }
    return nullptr;
}

struct BossLootRowUi {
    std::string itemId;
    float chance = 0.0f;
};

// Boss drops: inline drops take precedence, otherwise the referenced loot table entries (sorted by chance).
std::vector<BossLootRowUi> CollectBossLootRows(const BakedObjectDB& db, const BakedUnitProto& boss) {
    std::vector<BossLootRowUi> rows;
    if (!boss.inlineDrops.empty()) {
        for (const auto& d : boss.inlineDrops) rows.push_back({d.itemId, d.chance});
    } else if (!boss.lootTableId.empty()) {
        if (const auto* lt = db.getLootTableById(ProtoId(boss.lootTableId))) {
            for (const auto& e : lt->entries) rows.push_back({e.itemId, e.chance});
        }
    }
    std::sort(rows.begin(), rows.end(), [](const BossLootRowUi& a, const BossLootRowUi& b) {
        if (std::fabs(a.chance - b.chance) > 1e-6f) return a.chance > b.chance;
        return a.itemId < b.itemId;
    });
    return rows;
}

// Helper: draw a Boss card tooltip listing its signature abilities (icons, interruptible casts, zone_dot duration & heal/damage).
void DrawBossSkillsTooltip(SimWorld& sim, SceneRenderer& renderer, const DungeonThemeCardMeta& tc) {
    ImGui::BeginTooltip();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(tc.accentU32), "%s — 首领: %s", tc.nameZh, tc.bossNameZh);
    ImGui::TextDisabled("%s", tc.biomeZh);
    ImGui::Separator();
    // Find signature Boss unit proto associated with this card portrait/boss name
    const char* protoId = BossProtoIdForTheme(tc.theme);
    const BakedObjectDB& db = sim.objectDB();
    const BakedUnitProto* up = protoId ? db.getUnitById(ProtoId(protoId)) : nullptr;
    if (up) {
        for (const auto& abId : up->abilityList) {
            const auto* ab = db.getAbilityById(ProtoId(abId));
            if (!ab) continue;
            auto tex = renderer.getHdAbilityIconTexture(abId, "");
            if (tex) {
                ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(32.0f, 32.0f));
            } else {
                ImGui::Dummy(ImVec2(32.0f, 32.0f));
            }
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::BeginGroup();
            std::string nm = db.stringTable().lookup(ab->nameKey);
            ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.52f, 1.0f), "%s", nm.empty() ? abId.c_str() : nm.c_str());
            if (ab->castTimeSec > 0.01f) {
                ImGui::SameLine(0.0f, 6.0f);
                if (ab->interruptible) {
                    ImGui::TextColored(ImVec4(1.0f, 0.56f, 0.24f, 1.0f), "[读条 %.1fs · 可打断]", ab->castTimeSec);
                } else {
                    ImGui::TextColored(ImVec4(0.86f, 0.42f, 0.42f, 1.0f), "[读条 %.1fs · 不可打断]", ab->castTimeSec);
                }
            }

            const float baseDmg = ab->damageAtLevel(1);
            const float baseHeal = ab->healAtLevel(1);
            const float baseCd = ab->cooldownAtLevel(1);
            std::string detail;
            if (baseDmg > 0.0f) {
                if (ab->spellEffect == "zone_dot") {
                    detail = std::format("区域持续伤害 {:.0f}（持续 {:.1f}s）· 半径 {:.1f} · 冷却 {:.0f}s",
                                         baseDmg, ab->zoneDurationSec, ab->aoeRadius, baseCd);
                } else if (ab->spellEffect == "meteor_summon") {
                    detail = std::format("陨石伤害 {:.0f} + 召唤 x{} · 半径 {:.1f} · 冷却 {:.0f}s",
                                         baseDmg, std::max(1, ab->summonCount), ab->aoeRadius, baseCd);
                } else if (ab->castRange > 0.1f) {
                    detail = std::format("基础伤害 {:.0f} · 射程 {:.1f} · 半径 {:.1f} · 冷却 {:.0f}s",
                                         baseDmg, ab->castRange, ab->aoeRadius, baseCd);
                } else {
                    detail = std::format("基础伤害 {:.0f} · 半径 {:.1f} · 冷却 {:.0f}s",
                                         baseDmg, ab->aoeRadius, baseCd);
                }
            } else if (baseHeal > 0.0f) {
                if (ab->spellEffect == "zone_hot") {
                    detail = std::format("区域持续治疗 {:.0f}（持续 {:.1f}s）· 冷却 {:.0f}s",
                                         baseHeal, ab->zoneDurationSec, baseCd);
                } else {
                    detail = std::format("治疗恢复 {:.0f} · 冷却 {:.0f}s", baseHeal, baseCd);
                }
            } else if (ab->spellEffect == "summon" || !ab->summonProtoId.empty()) {
                detail = std::format("召唤援军 x{}（持续 {:.0f}s）· 冷却 {:.0f}s",
                                     std::max(1, ab->summonCount), ab->summonDurationSec, baseCd);
            } else if (ab->spellEffect == "polymorph") {
                detail = std::format("控场变羊（{:.1f}s）· 射程 {:.1f} · 冷却 {:.0f}s",
                                     ab->buffDuration, ab->castRange, baseCd);
            } else if (ab->spellEffect == "self_buff" || ab->hitsAllies) {
                detail = std::format("首领强化（{:.0f}s）· 冷却 {:.0f}s", ab->buffDuration, baseCd);
            } else {
                detail = std::format("辅助技能 · 冷却 {:.0f}s", baseCd);
            }
            ImGui::TextDisabled("%s", detail.c_str());
            ImGui::EndGroup();
        }

        // 掉落表：inlineDrops 优先，否则读 lootTableId 指向的掉落表，按几率降序
        const auto lootRows = CollectBossLootRows(db, *up);
        ImGui::Separator();
        if (lootRows.empty()) {
            ImGui::TextDisabled("掉落表：该首领暂未配置掉落");
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.45f, 1.0f), "掉落表（%zu 件 · 按几率排序）", lootRows.size());
            constexpr int kMaxLootRows = 14;
            for (int i = 0; i < static_cast<int>(lootRows.size()) && i < kMaxLootRows; ++i) {
                const auto& row = lootRows[static_cast<std::size_t>(i)];
                const auto* ip = db.getItemById(ProtoId(row.itemId));
                const std::string nm = ip ? db.stringTable().lookup(ip->nameKey) : row.itemId;
                const ItemRarity rar = ip ? ip->rarity : ItemRarity::Common;
                const Color4 rc = ItemRarityColor(rar);
                ImGui::TextColored(ImVec4(rc.r, rc.g, rc.b, 1.0f), "[%s] %s", ItemRarityNameZh(rar), nm.c_str());
                ImGui::SameLine(0.0f, 8.0f);
                if (ip) ImGui::TextDisabled("T%d · iLv %d · %.1f%%", ItemTierIndexFromItemLevel(ip->itemLevel), ip->itemLevel, row.chance * 100.0f);
                else ImGui::TextDisabled("%.1f%%", row.chance * 100.0f);
            }
            if (static_cast<int>(lootRows.size()) > kMaxLootRows) {
                ImGui::TextDisabled("… 还有 %d 件未列出", static_cast<int>(lootRows.size()) - kMaxLootRows);
            }
        }
    }
    ImGui::EndTooltip();
}

struct AffixMeta {
    uint32_t flag;
    const char* nameZh;
    const char* shortDesc;
    const char* fullDesc;
    const char* iconPath;
    ImU32 accentU32;
};

// 9 个大秘境词缀：2 个基础词缀（强韧/残暴按种子轮换）+ 7 个词缀池（按钥石层数 4/7/10/13 逐级解锁、按种子洗牌抽取）
constexpr AffixMeta kAffixMetas[9] = {
    {Affix_Fortified,  "强韧", "小怪+血/伤", "非首领敌人的最大生命值提高 25%，造成的伤害提高 15%。",
     "ui/icons/wow_skills/wow_shield_wall.png",  IM_COL32(138, 198, 248, 255)},
    {Affix_Tyrannical, "残暴", "首领+血/伤", "副本首领的最大生命值提高 35%，造成的伤害提高 25%。",
     "ui/icons/wow_skills/mortal_strike.png",    IM_COL32(248, 92, 82, 255)},
    {Affix_Raging,     "暴怒", "残血+45%伤", "敌方怪物生命值低于 30% 时进入狂暴状态，伤害提高 45%。",
     "ui/icons/wow_skills/wow_bloodlust.png",    IM_COL32(255, 138, 46, 255)},
    {Affix_Bolstering, "激励", "阵亡强化友军", "敌方非首领单位阵亡时，会强化周围存活友军的战斗力。",
     "ui/icons/class_skills/devotion_aura.png",  IM_COL32(252, 212, 74, 255)},
    {Affix_Volcanic,   "火山", "脚下周期喷火", "战斗中会周期性在玩家脚下触发炽热火山喷发，造成火焰伤害。",
     "ui/icons/wow_skills/molten_cataclysm.png", IM_COL32(255, 96, 42, 255)},
    {Affix_Bursting,   "崩裂", "阵亡全队掉血", "非首领敌人阵亡时，全体英雄受到其最大生命值 4% 的暗影伤害。",
     "ui/icons/wow_skills/arcane_explosion.png", IM_COL32(196, 108, 255, 255)},
    {Affix_Sanguine,   "血池", "阵亡留下血池", "非首领敌人阵亡时留下持续 8 秒的血池，站在其中的英雄受到暗影伤害。",
     "ui/icons/wow_skills/death_and_decay.png",  IM_COL32(232, 64, 112, 255)},
    {Affix_Quaking,    "震地", "周期脚下地震", "每 20 秒在所有英雄脚下生成 2 秒预警的地震，离开红圈可躲避。",
     "ui/icons/wow_skills/earthquake.png",       IM_COL32(206, 178, 118, 255)},
    {Affix_Grievous,   "重伤", "残血持续流血", "英雄生命值低于 90% 时，每秒流失 1.2% 最大生命值。",
     "ui/icons/wow_skills/carrion_swarm_skill.png", IM_COL32(150, 220, 96, 255)}
};
constexpr int kAffixMetaCount = static_cast<int>(std::size(kAffixMetas));

void DrawDungeonOrnateFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding = 6.0f, bool ornateGold = true) {
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(28, 23, 19, 244), IM_COL32(28, 23, 19, 244),
                                IM_COL32(13, 11, 10, 248), IM_COL32(13, 11, 10, 248));
    dl->AddRect(p0, p1,
                ornateGold ? IM_COL32(204, 162, 76, 238) : IM_COL32(136, 108, 58, 210),
                rounding, 0, ornateGold ? 1.6f : 1.2f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                IM_COL32(255, 226, 145, 40), std::max(0.0f, rounding - 1.0f), 0, 1.0f);
}

void DrawDungeonGlossyBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float ratio, ImU32 topCol, ImU32 botCol, const char* text) {
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    dl->AddRectFilled(p0, p1, IM_COL32(12, 11, 10, 238), 3.0f);
    if (ratio > 0.002f) {
        float fx = p0.x + (p1.x - p0.x) * ratio;
        dl->AddRectFilledMultiColor(p0, {fx, p1.y}, topCol, topCol, botCol, botCol);
        float midY = p0.y + (p1.y - p0.y) * 0.42f;
        dl->AddRectFilled({p0.x + 1.0f, p0.y + 1.0f}, {fx - 1.0f, midY}, IM_COL32(255, 255, 255, 42), 2.0f);
    }
    dl->AddRect(p0, p1, IM_COL32(158, 124, 60, 215), 3.0f, 0, 1.0f);
    if (text && text[0] != '\0') {
        ImVec2 ts = ImGui::CalcTextSize(text);
        ImVec2 tp{p0.x + ((p1.x - p0.x) - ts.x) * 0.5f, p0.y + ((p1.y - p0.y) - ts.y) * 0.5f - 0.5f};
        dl->AddText({tp.x + 1.0f, tp.y + 1.0f}, IM_COL32(0, 0, 0, 235), text);
        dl->AddText(tp, IM_COL32(252, 248, 235, 255), text);
    }
}

bool CaseInsensitiveContainsDung(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    auto toLower = [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); };
    std::string h;
    h.reserve(haystack.size());
    for (unsigned char c : haystack) h.push_back(toLower(c));
    std::string n;
    n.reserve(needle.size());
    for (unsigned char c : needle) n.push_back(toLower(c));
    return h.find(n) != std::string::npos;
}

} // namespace

void DrawWowDungeonFinderWindow(bool* pOpen,
                                WowDungeonFinderState& state,
                                const UnitInspectorView* hero,
                                EntityHandle heroHandle,
                                SimWorld& sim,
                                SceneRenderer& renderer,
                                AudioEngine& audio,
                                float animTimeSec) {
    if (!pOpen || !*pOpen) return;

    state.themeIdx = std::clamp(state.themeIdx, 0, kDungeonThemeCount - 1);
    state.level = std::clamp(state.level, 1, kMaxDungeonLevel);
    state.diffIdx = std::clamp(state.diffIdx, 0, 3);

    ImGui::SetNextWindowSize(ImVec2(920.0f, 610.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(820.0f, 540.0f), ImVec2(1300.0f, 860.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.064f, 0.056f, 0.050f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    if (!ImGui::Begin("艾泽拉斯大秘境 — 随机副本与平衡大厅 [D]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();
    const auto& selCard = kThemeCards[state.themeIdx];
    // Copy: the panel edits it locally and only pushes the change back on an actual edit.
    GameBalanceConfig cfg = sim.balanceConfig();
    const auto& ds = sim.dungeonState();
    int32_t heroLevelForRules = 1;
    if (hero && hero->unitLevel > 0) heroLevelForRules = hero->unitLevel;
    else if (heroHandle.valid()) heroLevelForRules = std::max(1, sim.getHeroLevel(heroHandle));
    const int32_t maxUnlockedDiffIdx =
        static_cast<int32_t>(MaxDungeonDifficultyForHeroLevel(heroLevelForRules));
    if (state.diffIdx > maxUnlockedDiffIdx) state.diffIdx = maxUnlockedDiffIdx;
    const auto diffEnum = static_cast<DungeonDifficulty>(state.diffIdx);
    const bool isMythicPlus = (diffEnum == DungeonDifficulty::MythicPlus);
    // 大秘境闭环：玩家持有持久化钥石（+2..+20），大秘境层数恒等于当前钥石等级。
    const int32_t myKeystoneLv = std::clamp(sim.getKeystoneLevel(1), kMinKeystoneLevel, kMaxKeystoneLevel);
    if (isMythicPlus) {
        state.level = myKeystoneLv;
    } else {
        // 非大秘境：副本等级跟随英雄等级，避免高等级英雄打低等级怪被秒杀。
        int32_t refLv = 0;
        if (hero && hero->unitLevel > 0) refLv = hero->unitLevel;
        else if (heroHandle.valid()) refLv = std::max(1, sim.getHeroLevel(heroHandle));
        if (refLv > 0 && state.syncedHeroLevel != refLv) {
            state.syncedHeroLevel = refLv;
            state.level = std::clamp(refLv, 1, kMaxDungeonLevel);
        }
    }
    const uint32_t activeAffixes = isMythicPlus
        ? RollDungeonAffixesForLevel(state.level, static_cast<uint64_t>(std::max(1, state.seed)))
        : state.affixes;

    // =========================================================================
    // 1. TOP ORNATE MYTHIC+ KEYSTONE BANNER
    // =========================================================================
    {
        ImVec2 h0 = ImGui::GetCursorScreenPos();
        float hw = ImGui::GetContentRegionAvail().x;
        float hh = 64.0f;
        ImVec2 h1{h0.x + hw, h0.y + hh};
        DrawDungeonOrnateFrame(wdl, h0, h1, 6.0f, true);

        // Circular Boss Medallion matching currently selected dungeon theme
        ImVec2 embC{h0.x + 32.0f, h0.y + hh * 0.5f};
        wdl->AddCircleFilled(embC, 23.0f, IM_COL32(16, 13, 11, 250), 28);
        auto bossTex = renderer.getHdPortraitTexture(selCard.portraitKey);
        if (bossTex) {
            wdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(bossTex)),
                                 {embC.x - 20.0f, embC.y - 20.0f}, {embC.x + 20.0f, embC.y + 20.0f},
                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 20.0f);
        }
        wdl->AddCircle(embC, 23.0f, selCard.accentU32, 28, 2.2f);

        // Title & Subtitle
        ImGui::SetCursorScreenPos({h0.x + 66.0f, h0.y + 8.0f});
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "史诗钥石与随机副本大厅 · %s", selCard.nameZh);
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextColored(ImVec4(0.84f, 0.78f, 0.65f, 1.0f), "关底首领: %s", selCard.bossNameZh);

        ImGui::SetCursorScreenPos({h0.x + 66.0f, h0.y + 33.0f});
        if (ds.active) {
            std::string statusTag;
            if (ds.completed) {
                if (ds.timed && ds.keystoneLevelAfter > 0) {
                    statusTag = (ds.keystoneLevelAfter > ds.keystoneLevelBefore)
                        ? std::format("[已通关 · 钥石 +{} → +{}]", ds.keystoneLevelBefore, ds.keystoneLevelAfter)
                        : std::format("[已通关 · 钥石维持 +{}]", ds.keystoneLevelAfter);
                } else {
                    statusTag = "[已通关]";
                }
            } else {
                statusTag = ds.bossDefeated ? "[首领已倒下]" : "[征战中]";
            }
            ImGui::TextColored(ds.completed ? ImVec4(0.32f, 0.96f, 0.44f, 1.0f) : ImVec4(1.0f, 0.72f, 0.28f, 1.0f),
                               "✦ 当前副本: %s  ·  击杀 %d/%d  %s",
                               ds.displayName.c_str(), ds.killedMonsters, ds.totalMonsters, statusTag.c_str());
        } else {
            ImGui::TextColored(ImVec4(0.76f, 0.84f, 0.94f, 1.0f),
                               "保留英雄全部装备、等级与天赋，按确定性种子即时生成多房间魔兽秘境");
        }

        // Right-side Keystone Tier Badge
        ImVec2 ks0{h1.x - 186.0f, h0.y + 8.0f};
        ImVec2 ks1{h1.x - 10.0f, h1.y - 8.0f};
        if (isMythicPlus) {
            float pulse = 0.50f + 0.50f * std::sin(animTimeSec * 3.4f);
            wdl->AddRect({ks0.x - 2.0f, ks0.y - 2.0f}, {ks1.x + 2.0f, ks1.y + 2.0f},
                         IM_COL32(198, 92, 255, static_cast<int>(65.0f + 95.0f * pulse)), 6.5f, 0, 2.0f);
        }
        wdl->AddRectFilledMultiColor(ks0, ks1,
                                     isMythicPlus ? IM_COL32(72, 26, 98, 240) : IM_COL32(60, 44, 16, 238),
                                     isMythicPlus ? IM_COL32(48, 18, 68, 240) : IM_COL32(42, 30, 12, 238),
                                     isMythicPlus ? IM_COL32(32, 12, 48, 248) : IM_COL32(28, 20, 9, 246),
                                     isMythicPlus ? IM_COL32(24, 10, 36, 248) : IM_COL32(22, 16, 8, 246));
        wdl->AddRect(ks0, ks1, isMythicPlus ? IM_COL32(214, 132, 255, 255) : IM_COL32(232, 188, 82, 245), 5.0f, 0, 1.6f);

        int32_t clearGold = 250 + state.level * 120;
        std::string ksTop = isMythicPlus ? std::format("钥石 +{} · 大秘境", myKeystoneLv)
                                         : std::format("Lv.{} · {}", state.level, DungeonDifficultyNameZh(diffEnum));
        std::string ksBot = isMythicPlus
            ? std::format("词缀 {} 个 · 限时+1~3", DungeonAffixCountForLevel(myKeystoneLv))
            : std::format("通关赏金 +{}金 +传说箱", clearGold);
        ImVec2 t1 = ImGui::CalcTextSize(ksTop.c_str());
        ImVec2 t2 = ImGui::CalcTextSize(ksBot.c_str());
        wdl->AddText({ks0.x + ((ks1.x - ks0.x) - t1.x) * 0.5f, ks0.y + 5.0f},
                     isMythicPlus ? IM_COL32(238, 186, 255, 255) : IM_COL32(255, 224, 96, 255), ksTop.c_str());
        wdl->AddText({ks0.x + ((ks1.x - ks0.x) - t2.x) * 0.5f, ks0.y + 25.0f},
                     IM_COL32(222, 208, 174, 225), ksBot.c_str());

        ImGui::SetCursorScreenPos({h0.x, h1.y + 8.0f});
    }

    // =========================================================================
    // 2. MODE SWITCHER TABS
    // =========================================================================
    {
        auto drawTab = [&](int idx, const char* label) {
            bool active = (state.activeTab == idx);
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.66f, 0.46f, 0.12f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.80f, 0.56f, 0.16f, 1.0f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.14f, 0.11f, 0.92f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.24f, 0.14f, 0.96f));
            }
            if (ImGui::Button(label, ImVec2(198.0f, 28.0f))) {
                state.activeTab = idx;
                audio.playSfx("sfx.click", 0.6f);
            }
            ImGui::PopStyleColor(2);
        };
        drawTab(0, "✦ 随机副本与大秘境##dtab0");
        ImGui::SameLine(0.0f, 8.0f);
        drawTab(1, "❖ 平衡参数实时调优##dtab1");
        ImGui::SameLine(0.0f, 8.0f);
        drawTab(2, "★ 经典技能快捷装配##dtab2");
    }

    ImGui::Spacing();
    const float bodyH = std::max(380.0f, ImGui::GetContentRegionAvail().y);
    const float bodyW = ImGui::GetContentRegionAvail().x;

    // =========================================================================
    // TAB 0: MYTHIC+ KEYSTONE & RANDOM DUNGEON LAUNCHER
    // =========================================================================
    if (state.activeTab == 0) {
        const float leftW = std::floor(bodyW * 0.38f);
        const float rightW = std::max(320.0f, bodyW - leftW - 10.0f);

        // ---- LEFT PANE: THEMED WARCRAFT DUNGEON CARDS (scrollable, 13 themes) ----
        ImGui::BeginChild("WowDungThemeList", ImVec2(leftW, bodyH), false, ImGuiWindowFlags_None);
        {
            ImDrawList* ldl = ImGui::GetWindowDrawList();
            const float leftWVisible = ImGui::GetContentRegionAvail().x;
            ImVec2 lp0 = ImGui::GetWindowPos();
            ImVec2 lp1{lp0.x + leftWVisible, lp0.y + bodyH};
            DrawDungeonOrnateFrame(ldl, lp0, lp1, 6.0f, false);

            ImGui::SetCursorScreenPos({lp0.x + 12.0f, lp0.y + 9.0f});
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.34f, 1.0f), "选择秘境主题 (%d 大魔兽经典副本)", static_cast<int>(kDungeonThemeCount));
            ldl->AddLine({lp0.x + 10.0f, lp0.y + 31.0f}, {lp1.x - 10.0f, lp0.y + 31.0f}, IM_COL32(174, 138, 66, 145), 1.1f);

            ImGui::SetCursorScreenPos({lp0.x + 9.0f, lp0.y + 40.0f});
            ImGui::BeginChild("WowDungCardScroll", ImVec2(leftWVisible - 14.0f, bodyH - 52.0f), false, ImGuiWindowFlags_None);
            ImDrawList* cdl = ImGui::GetWindowDrawList(); // child draw list so cards clip properly while scrolling
            const float cardGap = 7.0f;
            const float cardH = 72.0f;
            static bool sScrolledToThemeOnce = false;
            if (!sScrolledToThemeOnce) {
                sScrolledToThemeOnce = true;
                if (state.themeIdx > 4) ImGui::SetScrollY(std::max(0.0f, state.themeIdx - 2.0f) * (cardH + cardGap));
            }
            const float cardW = ImGui::GetContentRegionAvail().x - 2.0f;

            for (int ti = 0; ti < kDungeonThemeCount; ++ti) {
                const auto& tc = kThemeCards[ti];
                bool isSel = (state.themeIdx == ti);
                ImVec2 c0 = ImGui::GetCursorScreenPos();
                ImVec2 c1{c0.x + cardW, c0.y + cardH};

                ImGui::PushID(7400 + ti);
                if (ImGui::InvisibleButton("##dthemeCard", ImVec2(cardW, cardH))) {
                    state.themeIdx = ti;
                    audio.playSfx("sfx.click", 0.65f);
                }
                bool hov = ImGui::IsItemHovered();
                ImGui::PopID();
                ImGui::Dummy(ImVec2(1.0f, cardGap));

                cdl->AddRectFilledMultiColor(c0, c1,
                                             isSel ? tc.topBg : (hov ? IM_COL32(40, 32, 24, 236) : IM_COL32(22, 18, 16, 232)),
                                             isSel ? tc.topBg : (hov ? IM_COL32(40, 32, 24, 236) : IM_COL32(22, 18, 16, 232)),
                                             isSel ? tc.botBg : IM_COL32(14, 12, 11, 242),
                                             isSel ? tc.botBg : IM_COL32(14, 12, 11, 242));
                cdl->AddRect(c0, c1,
                             isSel ? tc.accentU32 : (hov ? IM_COL32(214, 174, 82, 225) : IM_COL32(114, 92, 52, 175)),
                             5.5f, 0, isSel ? 2.0f : 1.2f);

                // Boss HD Portrait thumbnail
                const float pSz = std::min(cardH - 12.0f, 54.0f);
                ImVec2 p0{c0.x + 8.0f, c0.y + (cardH - pSz) * 0.5f};
                ImVec2 p1{p0.x + pSz, p0.y + pSz};
                cdl->AddRectFilled(p0, p1, IM_COL32(12, 10, 9, 248), 5.0f);
                auto pt = renderer.getHdPortraitTexture(tc.portraitKey);
                if (pt) {
                    cdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(pt)),
                                         {p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                                         {0, 0}, {1, 1}, IM_COL32_WHITE, 4.0f);
                }
                cdl->AddRect(p0, p1, tc.accentU32, 5.0f, 0, 1.5f);

                const float tx = p1.x + 10.0f;
                cdl->AddText({tx, c0.y + 8.0f}, isSel ? tc.accentU32 : IM_COL32(248, 240, 218, 255), tc.nameZh);
                std::string bLine = std::format("首领: {}", tc.bossNameZh);
                cdl->AddText({tx, c0.y + 28.0f}, IM_COL32(218, 198, 146, 230), bLine.c_str());
                cdl->AddText({tx, c0.y + 46.0f}, IM_COL32(168, 160, 142, 200), tc.biomeZh);

                if (hov) DrawBossSkillsTooltip(sim, renderer, tc);
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::SameLine(0.0f, 10.0f);

        // ---- RIGHT PANE: KEYSTONE SETTINGS, AFFIX MEDALS, LIVE SCALING & LAUNCH ----
        ImGui::BeginChild("WowDungConfigPane", ImVec2(rightW, bodyH), false, ImGuiWindowFlags_NoScrollbar);
        {
            ImDrawList* rdl = ImGui::GetWindowDrawList();
            ImVec2 rp0 = ImGui::GetWindowPos();
            ImVec2 rp1{rp0.x + rightW, rp0.y + bodyH};
            DrawDungeonOrnateFrame(rdl, rp0, rp1, 6.0f, false);

            ImGui::SetCursorScreenPos({rp0.x + 12.0f, rp0.y + 10.0f});
            ImGui::BeginGroup();

            // 1. Difficulty Pills
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.34f, 1.0f), "✦ 难度与大秘境钥石层数");
            static constexpr const char* kDiffShort[4] = {"普通 1.0x", "英雄 1.45x", "史诗 2.0x", "大秘境 Mythic+"};
            static constexpr ImVec4 kDiffCols[4] = {
                {0.26f, 0.56f, 0.32f, 0.96f},
                {0.20f, 0.48f, 0.78f, 0.96f},
                {0.56f, 0.24f, 0.78f, 0.96f},
                {0.78f, 0.36f, 0.12f, 0.98f}
            };
            const float dBtnW = std::floor((rightW - 24.0f - 18.0f) / 4.0f);
            for (int di = 0; di < 4; ++di) {
                if (di > 0) ImGui::SameLine(0.0f, 6.0f);
                const bool unlocked = (di <= maxUnlockedDiffIdx);
                bool sel = (state.diffIdx == di);
                if (!unlocked) {
                    ImGui::BeginDisabled();
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.11f, 0.10f, 0.09f, 0.85f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.11f, 0.10f, 0.09f, 0.85f));
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Button, sel ? kDiffCols[di] : ImVec4(0.17f, 0.14f, 0.12f, 0.92f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kDiffCols[di]);
                }
                if (ImGui::Button(std::format("{}##ddiff{}", kDiffShort[di], di).c_str(), ImVec2(dBtnW, 28.0f))) {
                    state.diffIdx = di;
                    audio.playSfx("sfx.click", 0.6f);
                }
                ImGui::PopStyleColor(2);
                const bool lockedHovered = !unlocked && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
                if (!unlocked) ImGui::EndDisabled();
                if (lockedHovered) {
                    ImGui::SetTooltip("英雄达到 Lv.%d 解锁【%s】难度",
                                      di == 1 ? kDungeonHeroicUnlockLevel : kDungeonMythicUnlockLevel,
                                      DungeonDifficultyNameZh(static_cast<DungeonDifficulty>(di)));
                }
            }
            {
                if (heroLevelForRules < kDungeonHeroicUnlockLevel) {
                    ImGui::TextDisabled("副本分级：Lv.1-%d 仅普通 · 掉落 T0",
                                        kDungeonHeroicUnlockLevel - 1);
                } else if (heroLevelForRules < kDungeonMythicUnlockLevel) {
                    ImGui::TextDisabled("副本分级：Lv.%d-%d 解锁英雄 · 掉落 T1",
                                        kDungeonHeroicUnlockLevel, kDungeonMythicUnlockLevel - 1);
                } else {
                    ImGui::TextDisabled("副本分级：Lv.%d+ 史诗/大秘境 · 掉落 T2 及以上",
                                        kDungeonMythicUnlockLevel);
                }
            }

            // Keystone Level + Deterministic Seed Row
            if (isMythicPlus) {
                // 大秘境闭环：层数=玩家当前钥石等级（只读），通关后写回并自动沿用。
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(ImVec4(0.88f, 0.66f, 1.0f, 1.0f), "当前钥石: +%d 层", myKeystoneLv);
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::TextDisabled("(限时通关 +1~+3 写回 · 超时不变 · 放弃 -1)");
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::SetNextItemWidth(112.0f);
                ImGui::InputInt("##dungSeed", &state.seed, 0, 0);
                ImGui::SameLine(0.0f, 5.0f);
                if (ImGui::SmallButton("换种子/词缀##rndSeed")) {
                    state.seed = static_cast<int>((static_cast<uint32_t>(state.seed) * 1664525u + 1013904223u) & 0x7FFFFFFFu);
                    audio.playSfx("sfx.click", 0.6f);
                }
            } else {
                ImGui::SetNextItemWidth(std::max(140.0f, rightW - 265.0f));
                ImGui::SliderInt("秘境层数##dungLv", &state.level, 1, kMaxDungeonLevel, "Lv.%d");
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::SetNextItemWidth(112.0f);
                ImGui::InputInt("##dungSeed", &state.seed, 0, 0);
                ImGui::SameLine(0.0f, 5.0f);
                if (ImGui::SmallButton("换种子##rndSeed")) {
                    // Unsigned arithmetic: signed int multiplication here overflows (UB).
                    state.seed = static_cast<int>((static_cast<uint32_t>(state.seed) * 1664525u + 1013904223u) & 0x7FFFFFFFu);
                    audio.playSfx("sfx.click", 0.6f);
                }
            }

            ImGui::Spacing();

            // 2. Visual Mythic+ Affix Medal Cards (9 across, 5+4 two rows)
            if (isMythicPlus) {
                ImGui::TextColored(ImVec4(0.84f, 0.66f, 1.0f, 1.0f),
                                   "❖ 大秘境词缀轮换: 本次 %s (%d 个)",
                                   DungeonAffixNamesZh(activeAffixes).c_str(),
                                   DungeonAffixCountForLevel(state.level));
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::TextDisabled("Lv.2/4/7/10/13 解锁 1/2/3/4/5 个");
            } else {
                ImGui::TextColored(ImVec4(0.84f, 0.66f, 1.0f, 1.0f), "❖ 词缀组合 (点击切换启用 · 仅大秘境按层数自动轮换)");
            }
            const float afGap = 6.0f;
            const float afW = std::floor((rightW - 24.0f - afGap * 4.0f) / 5.0f);
            const float afH = 58.0f;
            for (int ai = 0; ai < kAffixMetaCount; ++ai) {
                if (ai % 5 != 0) ImGui::SameLine(0.0f, afGap);
                const auto& am = kAffixMetas[ai];
                const bool on = (activeAffixes & am.flag) != 0;
                ImGui::PushID(7600 + ai);
                ImVec2 a0 = ImGui::GetCursorScreenPos();
                ImVec2 a1{a0.x + afW, a0.y + afH};
                if (ImGui::InvisibleButton("##afCard", ImVec2(afW, afH))) {
                    if (!isMythicPlus) {
                        if ((state.affixes & am.flag) != 0) state.affixes &= ~am.flag;
                        else state.affixes |= am.flag;
                        audio.playSfx("sfx.click", 0.6f);
                    }
                }
                bool hov = ImGui::IsItemHovered();
                ImGui::PopID();

                rdl->AddRectFilledMultiColor(a0, a1,
                                             on ? IM_COL32(52, 38, 18, 240) : IM_COL32(20, 17, 15, 225),
                                             on ? IM_COL32(52, 38, 18, 240) : IM_COL32(20, 17, 15, 225),
                                             on ? IM_COL32(28, 20, 12, 246) : IM_COL32(13, 11, 10, 238),
                                             on ? IM_COL32(28, 20, 12, 246) : IM_COL32(13, 11, 10, 238));
                rdl->AddRect(a0, a1, on ? am.accentU32 : (hov ? IM_COL32(196, 160, 84, 215) : IM_COL32(94, 78, 52, 165)),
                             5.0f, 0, on ? 1.8f : 1.1f);

                const float icSz = 22.0f;
                ImVec2 ic0{a0.x + 5.0f, a0.y + (afH - icSz) * 0.5f};
                ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                rdl->AddRectFilled(ic0, ic1, IM_COL32(10, 9, 8, 245), 3.5f);
                auto afTex = renderer.getHdUiTexture(am.iconPath);
                if (afTex) {
                    rdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(afTex)),
                                         {ic0.x + 1.5f, ic0.y + 1.5f}, {ic1.x - 1.5f, ic1.y - 1.5f},
                                         {0, 0}, {1, 1}, on ? IM_COL32_WHITE : IM_COL32(130, 126, 120, 160), 3.0f);
                }
                rdl->AddRect(ic0, ic1, on ? am.accentU32 : IM_COL32(92, 82, 64, 170), 3.5f, 0, 1.3f);

                const float tx = ic1.x + 5.0f;
                rdl->AddText({tx, a0.y + 8.0f},
                             on ? am.accentU32 : IM_COL32(162, 154, 138, 210), am.nameZh);
                rdl->AddText({tx, a0.y + 28.0f},
                             on ? IM_COL32(228, 218, 192, 230) : IM_COL32(128, 122, 110, 185), am.shortDesc);

                if (hov) {
                    ImGui::BeginTooltip();
                    const char* statusTxt = isMythicPlus
                        ? (on ? "本次大秘境词缀" : "本次未随机到")
                        : (on ? "已启用" : "未启用");
                    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(am.accentU32), "词缀: %s (%s)", am.nameZh, statusTxt);
                    ImGui::Separator();
                    ImGui::PushTextWrapPos(260.0f);
                    ImGui::TextUnformatted(am.fullDesc);
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
            }

            ImGui::Spacing();

            // 3. Live Mob vs Boss Scaling Dashboard
            // P1 5 人联机：预览按实际存活队伍英雄数（1~5）缩放，与 SimCore 怪物按人数自动平衡一致
            const int32_t previewHeroes = std::max(1, sim.livePartyHeroCount());
            auto mobSc  = DungeonGenerator::ComputeMonsterScaling(cfg, state.level, diffEnum, activeAffixes, false, previewHeroes);
            auto bossSc = DungeonGenerator::ComputeMonsterScaling(cfg, state.level, diffEnum, activeAffixes, true, previewHeroes);

            ImGui::TextColored(ImVec4(0.55f, 0.90f, 1.0f, 1.0f), "★ 实时怪物与首领属性缩放预测");
            const float scGap = 8.0f;
            const float scW = std::floor((rightW - 24.0f - scGap) * 0.5f);
            const float scH = 88.0f;
            ImVec2 s0 = ImGui::GetCursorScreenPos();

            // 所选副本首领在当前等级档位下的真实可掉落装备摘要（按 T0 / T1 / T2+ 阶位过滤）
            auto bossLootSummary = [&]() -> std::string {
                const int32_t ti = std::clamp(state.themeIdx, 0, kDungeonThemeCount - 1);
                const char* bpId = BossProtoIdForTheme(kThemeCards[ti].theme);
                const auto* bup = bpId ? sim.objectDB().getUnitById(ProtoId(bpId)) : nullptr;
                if (!bup) return "掉落未知";
                const LootTierBand band = DungeonLootTierBandForLevel(heroLevelForRules);
                const char* tierTag = band.maxTier <= 0 ? "T0" : (band.maxTier == 1 ? "T1" : "T2+");
                const auto rows = CollectBossLootRows(sim.objectDB(), *bup);
                if (rows.empty()) return std::format("掉落阶位 {}", tierTag);
                int32_t eq = 0, leg = 0, epic = 0, rare = 0;
                for (const auto& r : rows) {
                    const auto* ip = sim.objectDB().getItemById(ProtoId(r.itemId));
                    if (!ip || ip->itemKind == "equipment") {
                        if (ip) {
                            const int32_t t = ItemTierIndexFromItemLevel(ip->itemLevel);
                            if (t < band.minTier || t > band.maxTier) continue;
                        }
                        ++eq;
                        switch (ip ? ip->rarity : ItemRarity::Common) {
                            case ItemRarity::Legendary:
                            case ItemRarity::Mythic: ++leg; break;
                            case ItemRarity::Epic: ++epic; break;
                            case ItemRarity::Rare: ++rare; break;
                            default: break;
                        }
                    }
                }
                if (eq == 0) return std::format("掉落阶位 {} · 按副本分级发放", tierTag);
                return std::format("掉落 {} · {}件(传{} 史{} 稀{})", tierTag, eq, leg, epic, rare);
            };

            auto drawScaleCard = [&](ImVec2 p0, const char* title, ImU32 accent, const ScaledMonsterStats& sc, bool isBoss) {
                ImVec2 p1{p0.x + scW, p0.y + scH};
                rdl->AddRectFilled(p0, p1, IM_COL32(18, 15, 13, 232), 5.0f);
                rdl->AddRect(p0, p1, accent, 5.0f, 0, 1.3f);
                rdl->AddText({p0.x + 10.0f, p0.y + 6.0f}, accent, title);
                std::string l1 = std::format("生命倍率: x{:.2f}   ·   伤害倍率: x{:.2f}", sc.hpMult, sc.dmgMult);
                std::string l2 = std::format("额外护甲: +{:.1f}   ·   赏金倍率: x{:.2f}", sc.bonusArmor, sc.goldMult);
                std::string l3 = isBoss
                    ? std::format("经验倍率: x{:.2f}   ·   {}", sc.expMult, bossLootSummary())
                    : std::format("经验倍率: x{:.2f}   ·   精英/小怪群落", sc.expMult);
                rdl->AddText({p0.x + 10.0f, p0.y + 27.0f}, IM_COL32(246, 238, 218, 245), l1.c_str());
                rdl->AddText({p0.x + 10.0f, p0.y + 46.0f}, IM_COL32(215, 206, 184, 230), l2.c_str());
                rdl->AddText({p0.x + 10.0f, p0.y + 65.0f}, IM_COL32(168, 218, 176, 220), l3.c_str());
            };
            drawScaleCard(s0, "普通与精英怪物", IM_COL32(118, 198, 248, 240), mobSc, false);
            drawScaleCard({s0.x + scW + scGap, s0.y}, "关底首领 (Boss)", IM_COL32(255, 166, 68, 245), bossSc, true);
            ImGui::Dummy(ImVec2(rightW - 24.0f, scH + 4.0f));

            // 4. Live Dungeon Progress Bar (when inside a dungeon)
            if (ds.active) {
                float pRatio = static_cast<float>(ds.killedMonsters) / static_cast<float>(std::max(1, ds.totalMonsters));
                ImVec2 pb0 = ImGui::GetCursorScreenPos();
                ImVec2 pb1{pb0.x + rightW - 24.0f, pb0.y + 22.0f};
                std::string pbTxt = std::format("当前秘境进度: {}  ({} / {} 击杀 · {:.0f}%)",
                                                ds.displayName, ds.killedMonsters, ds.totalMonsters, pRatio * 100.0f);
                if (ds.timed) {
                    const float rem = ds.remainingSec();
                    pbTxt += std::format("  ·  限时 {:02d}:{:02d}{}", static_cast<int>(rem) / 60, static_cast<int>(rem) % 60,
                                         ds.timedOut ? " [超时]" : "");
                }
                DrawDungeonGlossyBar(rdl, pb0, pb1, pRatio,
                                     ds.completed ? IM_COL32(58, 212, 84, 255) : IM_COL32(178, 72, 236, 255),
                                     ds.completed ? IM_COL32(26, 126, 42, 255) : IM_COL32(102, 28, 156, 255),
                                     pbTxt.c_str());
                ImGui::Dummy(ImVec2(rightW - 24.0f, 26.0f));
                ImGui::SetCursorScreenPos({pb0.x, pb1.y + 6.0f});
                if (ImGui::SmallButton("⚑ 平滑重置当前副本 (同种子重开)##wowResetDung")) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick() + 1;
                    cmd.kind = SimCommandKind::ResetDungeon;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.7f);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("✦ 离开副本返回艾泽拉斯##wowExitDung")) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick() + 1;
                    cmd.kind = SimCommandKind::ExitDungeon;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.7f);
                }
                ImGui::Dummy(ImVec2(rightW - 24.0f, 22.0f));
            }
            ImGui::EndGroup();

            // 5. Bottom Ornate Launch Button
            ImGui::SetCursorScreenPos({rp0.x + 12.0f, rp1.y - 48.0f});
            rdl->AddLine({rp0.x + 12.0f, rp1.y - 54.0f}, {rp1.x - 12.0f, rp1.y - 54.0f}, IM_COL32(178, 142, 68, 145), 1.2f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.44f, 0.10f, 0.98f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.58f, 0.14f, 1.0f));
            std::string goLbl = isMythicPlus
                ? std::format("✦ 使用钥石 +{} 开启【{}】大秘境 ({} 个词缀 · 通关写回钥石等级)##wowEnterDung",
                              myKeystoneLv, selCard.nameZh, DungeonAffixCountForLevel(myKeystoneLv))
                : std::format("✦ 开启【{}】Lv.{} {} (保留装备与等级并传送入本)##wowEnterDung",
                              selCard.nameZh, state.level, DungeonDifficultyNameZh(diffEnum));
            if (ImGui::Button(goLbl.c_str(), ImVec2(rightW - 24.0f, 36.0f))) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.kind = SimCommandKind::EnterDungeon;
                cmd.slotIndex = state.themeIdx;
                cmd.level = state.level;
                cmd.targetPos = {static_cast<float>(state.diffIdx), static_cast<float>(activeAffixes)};
                cmd.protoOrAbilityId = std::to_string(static_cast<uint64_t>(std::max(1, state.seed)));
                sim.submitCommand(std::move(cmd));
                audio.playSfx("sfx.levelup", 0.85f);
            }
            ImGui::PopStyleColor(2);
        }
        ImGui::EndChild();
    }
    // =========================================================================
    // TAB 1: REAL-TIME GAME BALANCE TUNING
    // =========================================================================
    else if (state.activeTab == 1) {
        ImGui::BeginChild("WowDungBalancePane", ImVec2(bodyW, bodyH), false);
        ImDrawList* bdl = ImGui::GetWindowDrawList();
        ImVec2 bp0 = ImGui::GetWindowPos();
        ImVec2 bp1{bp0.x + bodyW, bp0.y + bodyH};
        DrawDungeonOrnateFrame(bdl, bp0, bp1, 6.0f, false);

        ImGui::SetCursorScreenPos({bp0.x + 16.0f, bp0.y + 14.0f});
        ImGui::BeginGroup();
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "❖ 数据驱动游戏平衡与秘境缩放参数 (实时生效)");
        ImGui::SameLine(0.0f, 20.0f);
        if (ImGui::SmallButton("恢复官方默认平衡##rstBal")) {
            cfg = GameBalanceConfig{};
            sim.balanceConfig() = cfg;
            audio.playSfx("sfx.click", 0.7f);
        }
        ImGui::Spacing();

        ImGui::PushItemWidth(std::min(420.0f, bodyW - 240.0f));
        bool balEdited = false;
        balEdited |= ImGui::SliderFloat("每级怪物生命成长", &cfg.hpScalePerLevel, 0.05f, 1.0f, "+%.0f%% / 级");
        balEdited |= ImGui::SliderFloat("每级生命复利成长", &cfg.hpScaleQuadratic, 0.0f, 0.10f, "+%.3f / 级^2");
        balEdited |= ImGui::SliderFloat("每级怪物伤害成长", &cfg.dmgScalePerLevel, 0.05f, 1.0f, "+%.0f%% / 级");
        balEdited |= ImGui::SliderFloat("每级怪物额外护甲", &cfg.armorScalePerLevel, 0.0f, 72.0f, "+%.1f 护甲 / 级");
        balEdited |= ImGui::SliderFloat("每级经验/金币奖励成长", &cfg.expScalePerLevel, 0.05f, 1.0f, "+%.0f%% / 级");
        cfg.goldScalePerLevel = cfg.expScalePerLevel;
        balEdited |= ImGui::SliderFloat("大秘境指数缩放底数", &cfg.mythicPlusExpBase, 1.04f, 1.30f, "%.2fx / 层");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        balEdited |= ImGui::SliderFloat("全局玩家伤害倍率", &cfg.globalPlayerDmgMult, 0.25f, 4.0f, "%.2fx");
        balEdited |= ImGui::SliderFloat("全局怪物伤害倍率", &cfg.globalMonsterDmgMult, 0.25f, 4.0f, "%.2fx");
        if (balEdited) sim.balanceConfig() = cfg;
        ImGui::PopItemWidth();
        ImGui::EndGroup();
        ImGui::EndChild();
    }
    // =========================================================================
    // TAB 2: CLASSIC WOW ABILITY TRAINER (34+ ABILITIES QUICK EQUIP)
    // =========================================================================
    else {
        ImGui::BeginChild("WowDungTrainerPane", ImVec2(bodyW, bodyH), false, ImGuiWindowFlags_NoScrollbar);
        ImDrawList* tdl = ImGui::GetWindowDrawList();
        ImVec2 tp0 = ImGui::GetWindowPos();
        ImVec2 tp1{tp0.x + bodyW, tp0.y + bodyH};
        DrawDungeonOrnateFrame(tdl, tp0, tp1, 6.0f, false);

        ImGui::SetCursorScreenPos({tp0.x + 12.0f, tp0.y + 10.0f});
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "★ 魔兽世界经典技能库 (自由装配至当前选中英雄)");
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputTextWithHint("##abTrSearch", "搜索技能名称或 ID...", state.abilitySearchBuf, sizeof(state.abilitySearchBuf));
        if (!hero || !heroHandle.valid()) {
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "请先选中一名己方英雄");
        }
        tdl->AddLine({tp0.x + 10.0f, tp0.y + 38.0f}, {tp1.x - 10.0f, tp0.y + 38.0f}, IM_COL32(174, 138, 66, 145), 1.1f);

        ImGui::SetCursorScreenPos({tp0.x + 10.0f, tp0.y + 44.0f});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::BeginChild("WowTrainerGridScroll", ImVec2(bodyW - 20.0f, std::max(200.0f, bodyH - 54.0f)), false);
        {
            const auto& abs = sim.objectDB().abilities();
            std::string_view clsKey = (hero && hero->isHero) ? HeroClassKey(hero->heroClass) : std::string_view{};
            ImDrawList* gdl = ImGui::GetWindowDrawList();
            const float gW = ImGui::GetContentRegionAvail().x;
            const float cGap = 7.0f;
            const float cW = std::floor((gW - cGap * 2.0f) / 3.0f);
            const float cH = 56.0f;

            int shown = 0;
            for (int ai = 0; ai < static_cast<int>(abs.size()); ++ai) {
                const auto& a = abs[static_cast<std::size_t>(ai)];
                std::string dispName = sim.objectDB().stringTable().lookup(a.nameKey);
                if (state.abilitySearchBuf[0] != '\0' &&
                    !CaseInsensitiveContainsDung(dispName, state.abilitySearchBuf) &&
                    !CaseInsensitiveContainsDung(a.idStr, state.abilitySearchBuf)) {
                    continue;
                }
                if (shown % 3 != 0) ImGui::SameLine(0.0f, cGap);
                ++shown;

                Color4 sc = DamageSchoolColor(a.damageSchool);
                ImU32 scU32 = IM_COL32(static_cast<int>(sc.r * 255), static_cast<int>(sc.g * 255), static_cast<int>(sc.b * 255), 255);

                ImGui::PushID(7900 + ai);
                ImVec2 c0 = ImGui::GetCursorScreenPos();
                ImVec2 c1{c0.x + cW, c0.y + cH};
                bool clicked = ImGui::InvisibleButton("##trAbCard", ImVec2(cW, cH));
                bool hov = ImGui::IsItemHovered();
                ImGui::PopID();

                gdl->AddRectFilled(c0, c1, hov ? IM_COL32(44, 34, 22, 240) : IM_COL32(22, 18, 16, 232), 5.0f);
                gdl->AddRect(c0, c1, hov ? IM_COL32(252, 218, 108, 255) : IM_COL32(118, 94, 52, 185), 5.0f, 0, hov ? 1.6f : 1.1f);

                const float icSz = 40.0f;
                ImVec2 ic0{c0.x + 7.0f, c0.y + (cH - icSz) * 0.5f};
                ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                gdl->AddRectFilled(ic0, ic1, IM_COL32(12, 10, 9, 248), 4.0f);
                auto abTex = renderer.getHdAbilityIconTexture(a.idStr, clsKey);
                if (abTex) {
                    gdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(abTex)),
                                         {ic0.x + 1.5f, ic0.y + 1.5f}, {ic1.x - 1.5f, ic1.y - 1.5f},
                                         {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
                }
                gdl->AddRect(ic0, ic1, scU32, 4.0f, 0, 1.5f);

                const float tx = ic1.x + 8.0f;
                gdl->PushClipRect({tx, c0.y + 4.0f}, {c1.x - 6.0f, c1.y - 4.0f}, true);
                gdl->AddText({tx, c0.y + 8.0f}, scU32, dispName.c_str());
                std::string sub = std::format("{} · 耗{:.0f} · {:.1f}s",
                                              DamageSchoolNameZh(a.damageSchool), a.manaCostAtLevel(1), a.cooldownAtLevel(1));
                gdl->AddText({tx, c0.y + 30.0f}, IM_COL32(186, 176, 152, 215), sub.c_str());
                gdl->PopClipRect();

                if (clicked && hero && heroHandle.valid()) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::LearnExtraAbility;
                    cmd.units = {heroHandle};
                    cmd.protoOrAbilityId = a.idStr;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.levelup", 0.78f);
                }
                if (hov) {
                    AbilityView av;
                    av.abilityId = a.idStr;
                    av.displayName = dispName;
                    av.hotkey = a.hotkey;
                    av.targetType = a.targetType;
                    av.spellEffect = a.spellEffect;
                    av.damageSchool = a.damageSchool;
                    av.level = 1;
                    av.maxLevel = a.maxLevel;
                    av.damage = a.damageAtLevel(1);
                    av.nextDamage = a.damageAtLevel(std::min(a.maxLevel, 2));
                    av.heal = a.healAtLevel(1);
                    av.nextHeal = a.healAtLevel(std::min(a.maxLevel, 2));
                    av.manaCost = a.manaCostAtLevel(1);
                    av.nextManaCost = a.manaCostAtLevel(std::min(a.maxLevel, 2));
                    av.maxCooldownSec = a.cooldownAtLevel(1);
                    av.nextCooldownSec = a.cooldownAtLevel(std::min(a.maxLevel, 2));
                    av.castRange = a.castRange;
                    av.aoeRadius = a.aoeRadius;
                    av.isPassive = a.isPassive;
                    av.triggersGcd = a.triggersGcd;
                    UnitInspectorView fallbackHero;
                    DrawWowAbilityTooltip(av, hero ? *hero : fallbackHero, sim.objectDB(), renderer);
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::EndChild();
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

} // namespace wce
