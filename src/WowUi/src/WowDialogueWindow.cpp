#include "WowUi/WowDialogueWindow.hpp"
#include "WowUi/WowCharacterSheet.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace wce {
namespace {

enum class DialogueChoiceKind : uint8_t {
    Close = 0,
    Continue,
    GiftReward,
    GrantQuest,
    CompleteQuest
};

ImU32 DialogueRarityU32(ItemRarity r, int alpha = 255) {
    Color4 c = ItemRarityColor(r);
    return IM_COL32(static_cast<int>(c.r * 255.0f),
                    static_cast<int>(c.g * 255.0f),
                    static_cast<int>(c.b * 255.0f),
                    alpha);
}

ImVec4 DialogueRarityVec4(ItemRarity r) {
    Color4 c = ItemRarityColor(r);
    return ImVec4(c.r, c.g, c.b, 1.0f);
}

void DrawDialogueBannerFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float r = 6.0f) {
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(30, 23, 18, 246), IM_COL32(30, 23, 18, 246),
                                IM_COL32(14, 11, 10, 250), IM_COL32(14, 11, 10, 250));
    dl->AddRect(p0, p1, IM_COL32(208, 166, 78, 242), r, 0, 1.6f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                IM_COL32(255, 228, 148, 42), std::max(0.0f, r - 1.0f), 0, 1.0f);
}

void DrawDialogueParchmentPage(ImDrawList* dl, ImVec2 p0, ImVec2 p1, bool leftPage) {
    ImU32 outerCol = IM_COL32(36, 28, 20, 244);
    ImU32 innerCol = IM_COL32(21, 17, 13, 248);
    if (leftPage) {
        dl->AddRectFilledMultiColor(p0, p1, outerCol, innerCol, outerCol, innerCol);
    } else {
        dl->AddRectFilledMultiColor(p0, p1, innerCol, outerCol, innerCol, outerCol);
    }
    dl->AddRect(p0, p1, IM_COL32(178, 142, 68, 225), 6.0f, 0, 1.5f);
    dl->AddRect({p0.x + 3.0f, p0.y + 3.0f}, {p1.x - 3.0f, p1.y - 3.0f},
                IM_COL32(242, 202, 110, 44), 4.0f, 0, 1.0f);
}

void DrawDialogueGlossyBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float ratio, ImU32 topCol, ImU32 botCol, const char* text) {
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    dl->AddRectFilled(p0, p1, IM_COL32(12, 11, 10, 238), 3.0f);
    if (ratio > 0.002f) {
        float fx = p0.x + (p1.x - p0.x) * ratio;
        dl->AddRectFilledMultiColor(p0, {fx, p1.y}, topCol, topCol, botCol, botCol);
        float midY = p0.y + (p1.y - p0.y) * 0.42f;
        dl->AddRectFilled({p0.x + 1.0f, p0.y + 1.0f}, {fx - 1.0f, midY}, IM_COL32(255, 255, 255, 42), 2.0f);
    }
    dl->AddRect(p0, p1, IM_COL32(156, 124, 60, 215), 3.0f, 0, 1.0f);
    if (text && text[0] != '\0') {
        ImVec2 ts = ImGui::CalcTextSize(text);
        ImVec2 tp{p0.x + ((p1.x - p0.x) - ts.x) * 0.5f, p0.y + ((p1.y - p0.y) - ts.y) * 0.5f - 0.5f};
        dl->AddText({tp.x + 1.0f, tp.y + 1.0f}, IM_COL32(0, 0, 0, 235), text);
        dl->AddText(tp, IM_COL32(252, 248, 235, 255), text);
    }
}

const DialogueTreeDef* FindDialogueTree(const SimWorld& sim, std::string_view dialogueId) {
    for (const auto& d : sim.dialogues()) {
        if (d.id == dialogueId) return &d;
    }
    return nullptr;
}

const QuestDef* FindQuestDef(const SimWorld& sim, std::string_view questId) {
    if (questId.empty()) return nullptr;
    for (const auto& q : sim.quests()) {
        if (q.id == questId) return &q;
    }
    return nullptr;
}

DialogueChoiceKind ClassifyChoice(const DialogueChoiceDef& ch) noexcept {
    if (!ch.completeQuestId.empty()) return DialogueChoiceKind::CompleteQuest;
    if (!ch.grantQuestId.empty())    return DialogueChoiceKind::GrantQuest;
    if (!ch.giveItemId.empty() || ch.rewardGold > 0) return DialogueChoiceKind::GiftReward;
    if (!ch.nextNodeId.empty())      return DialogueChoiceKind::Continue;
    return DialogueChoiceKind::Close;
}

std::string ResolveNpcPortraitKey(const ActiveDialogueSession& sess,
                                  const DialogueNodeDef& node,
                                  const DialogueTreeDef* tree,
                                  const SimWorld& sim) {
    if (sess.npc.valid()) {
        if (auto npcView = sim.inspectUnit(sess.npc); npcView && !npcView->modelKind.empty()) {
            return npcView->modelKind;
        }
    }
    std::string combined = node.speaker + " " + (tree ? tree->npcName : "");
    if (combined.find("铁匠") != std::string::npos || combined.find("Blacksmith") != std::string::npos) return "blacksmith";
    if (combined.find("地精") != std::string::npos || combined.find("商人") != std::string::npos) return "goblin_shop";
    if (combined.find("军需") != std::string::npos) return "quartermaster";
    if (combined.find("长老") != std::string::npos || combined.find("牧师") != std::string::npos ||
        combined.find("先知") != std::string::npos) return "priest";
    if (combined.find("法师") != std::string::npos || combined.find("奥术") != std::string::npos) return "mage";
    if (combined.find("领主") != std::string::npos || combined.find("巡礼") != std::string::npos ||
        combined.find("圣骑") != std::string::npos) return "paladin";
    return "paladin";
}

ItemSlotView BuildDialogueItemPreview(const BakedItemProto& ip, const BakedObjectDB& db) {
    ItemSlotView v;
    v.slot = -1;
    v.occupied = true;
    v.itemId = ip.idStr;
    v.displayName = db.stringTable().lookup(ip.nameKey);
    v.itemKind = ip.itemKind;
    v.rarity = ip.rarity;
    v.itemLevel = ip.itemLevel;
    v.equipSlot = ip.equipSlot;
    v.armorClass = ip.armorClass;
    v.handedness = ip.handedness;
    v.charges = ip.maxCharges;
    v.weaponMinDmg = ip.weaponMinDmg;
    v.weaponMaxDmg = ip.weaponMaxDmg;
    v.weaponAspd = ip.weaponAttackSpeed;
    v.weaponRangeBonus = ip.weaponRangeBonus;
    v.blockChance = ip.blockChance;
    v.blockValue = ip.blockValue;
    v.bonusHp = ip.bonusHp;
    v.bonusMana = ip.bonusMana;
    v.bonusStr = ip.bonusStr;
    v.bonusAgi = ip.bonusAgi;
    v.bonusInt = ip.bonusInt;
    v.bonusSta = ip.bonusSta;
    v.bonusSpi = ip.bonusSpi;
    v.bonusDamage = ip.bonusDamage;
    v.bonusAttackPower = ip.bonusAttackPower;
    v.bonusSpellDamage = ip.bonusSpellDamage;
    v.bonusArmor = ip.bonusArmor;
    v.bonusSpeedPct = ip.bonusSpeedPct;
    v.bonusAspdPct = ip.bonusAspdPct;
    v.bonusCrit = ip.bonusCrit;
    v.bonusDodge = ip.bonusDodge;
    v.bonusHit = ip.bonusHit;
    v.bonusSpellHit = ip.bonusSpellHit;
    v.bonusHit = ip.bonusHit;
    v.bonusSpellHit = ip.bonusSpellHit;
    v.bonusMagicResist = ip.bonusMagicResist;
    v.healOnUse = ip.healOnUse;
    v.manaOnUse = ip.manaOnUse;
    v.healPctOnUse = ip.healPctOnUse;
    v.manaPctOnUse = ip.manaPctOnUse;
    v.useCooldownSec = ip.useCooldownSec;
    v.goldCost = ip.goldCost;
    v.setId = ip.setIdStr;
    if (!ip.setIdStr.empty()) {
        if (const auto* sp = db.getSetById(ProtoId(ip.setIdStr))) {
            v.setName = db.stringTable().lookup(sp->nameKey);
        }
    }
    return v;
}

struct ConditionEval {
    bool hasAny = false;
    bool levelReq = false;
    bool levelOk = true;
    int32_t curLevel = 1;

    bool itemReq = false;
    bool itemOk = true;
    std::string reqItemName;

    bool questReq = false;
    bool questOk = true;
    std::string reqQuestTitle;
    bool questMustBeCompleted = false;
    bool questFoundCompleted = false;
};

ConditionEval EvaluateChoiceConditions(const DialogueChoiceDef& ch, const SimWorld& sim, EntityHandle heroH) {
    ConditionEval ev;
    if (ch.reqHeroLevel > 0) {
        ev.hasAny = true;
        ev.levelReq = true;
        ev.curLevel = heroH.valid() ? sim.getHeroLevel(heroH) : 0;
        ev.levelOk = (ev.curLevel >= ch.reqHeroLevel);
    }
    if (!ch.reqItemId.empty()) {
        ev.hasAny = true;
        ev.itemReq = true;
        ev.itemOk = heroH.valid() && sim.hasItem(heroH, ch.reqItemId);
        if (const auto* ip = sim.objectDB().getItemById(ProtoId(ch.reqItemId))) {
            ev.reqItemName = sim.objectDB().stringTable().lookup(ip->nameKey);
        } else {
            ev.reqItemName = ch.reqItemId;
        }
    }
    if (!ch.reqQuestId.empty()) {
        ev.hasAny = true;
        ev.questReq = true;
        ev.questMustBeCompleted = ch.reqQuestCompleted;
        const QuestDef* q = FindQuestDef(sim, ch.reqQuestId);
        if (q) {
            ev.reqQuestTitle = q->title;
            ev.questFoundCompleted = q->completed;
            ev.questOk = (!ch.reqQuestCompleted || q->completed);
        } else {
            ev.reqQuestTitle = ch.reqQuestId;
            ev.questOk = false;
        }
    }
    return ev;
}

void DrawChoiceBadge(ImDrawList* dl,
                     ImVec2 ctr,
                     float rad,
                     DialogueChoiceKind kind,
                     bool avail,
                     float animTimeSec) {
    if (!avail) {
        dl->AddCircleFilled(ctr, rad, IM_COL32(62, 18, 18, 240), 20);
        dl->AddCircle(ctr, rad, IM_COL32(228, 76, 68, 245), 20, 1.6f);
        const char* g = "✕";
        ImVec2 gs = ImGui::CalcTextSize(g);
        dl->AddText({ctr.x - gs.x * 0.5f, ctr.y - gs.y * 0.5f - 0.5f}, IM_COL32(255, 118, 108, 255), g);
        return;
    }

    ImU32 fillCol = IM_COL32(34, 28, 22, 245);
    ImU32 ringCol = IM_COL32(188, 152, 76, 245);
    const char* glyph = "»";
    bool pulse = false;

    switch (kind) {
        case DialogueChoiceKind::CompleteQuest:
            fillCol = IM_COL32(22, 68, 34, 248);
            ringCol = IM_COL32(255, 222, 76, 255);
            glyph = "?";
            pulse = true;
            break;
        case DialogueChoiceKind::GrantQuest:
            fillCol = IM_COL32(76, 52, 14, 248);
            ringCol = IM_COL32(255, 214, 72, 255);
            glyph = "!";
            pulse = true;
            break;
        case DialogueChoiceKind::GiftReward:
            fillCol = IM_COL32(58, 30, 74, 245);
            ringCol = IM_COL32(226, 168, 255, 255);
            glyph = "★";
            break;
        case DialogueChoiceKind::Continue:
            fillCol = IM_COL32(26, 46, 72, 245);
            ringCol = IM_COL32(110, 198, 255, 255);
            glyph = "»";
            break;
        case DialogueChoiceKind::Close:
            fillCol = IM_COL32(34, 30, 26, 235);
            ringCol = IM_COL32(146, 128, 96, 210);
            glyph = "·";
            break;
    }

    if (pulse) {
        float p = 0.5f + 0.5f * std::sin(animTimeSec * 4.2f);
        dl->AddCircle(ctr, rad + 2.4f, IM_COL32(255, 220, 78, static_cast<int>(70.0f + 110.0f * p)), 20, 1.8f);
    }
    dl->AddCircleFilled(ctr, rad, fillCol, 20);
    dl->AddCircle(ctr, rad, ringCol, 20, 1.6f);
    ImVec2 gs = ImGui::CalcTextSize(glyph);
    dl->AddText({ctr.x - gs.x * 0.5f, ctr.y - gs.y * 0.5f - 0.5f}, ringCol, glyph);
}

void DrawQuestPreviewCard(ImDrawList* dl,
                          const SimWorld& sim,
                          const QuestDef& q,
                          const char* headerLabel,
                          ImVec4 headerColor,
                          float cardW) {
    ImGui::TextColored(headerColor, "%s", headerLabel);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.09f, 0.07f, 0.78f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(headerColor.x * 0.85f, headerColor.y * 0.85f, headerColor.z * 0.85f, 0.85f));
    ImGui::BeginChild("##DlgQuestPreviewBox", ImVec2(cardW, 0.0f),
                      ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
    {
        ImDrawList* qdl = ImGui::GetWindowDrawList();
        const float iw = ImGui::GetContentRegionAvail().x;

        ImGui::TextColored(q.primary ? ImVec4(1.0f, 0.82f, 0.30f, 1.0f) : ImVec4(0.45f, 0.78f, 1.0f, 1.0f),
                           "[%s]", q.primary ? "主线" : "支线");
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::TextColored(q.completed ? ImVec4(0.32f, 0.96f, 0.44f, 1.0f) : ImVec4(0.98f, 0.94f, 0.80f, 1.0f),
                           "%s%s", q.title.c_str(), q.completed ? " (已完成)" : "");

        if (!q.description.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.84f, 0.80f, 0.68f, 1.0f));
            ImGui::TextWrapped("%s", q.description.c_str());
            ImGui::PopStyleColor();
        }

        if (!q.objectives.empty()) {
            ImGui::Spacing();
            for (const auto& o : q.objectives) {
                int32_t tgt = std::max(1, o.target);
                bool done = q.completed || o.completed || (o.current >= tgt);
                float ratio = done ? 1.0f : std::clamp(static_cast<float>(o.current) / static_cast<float>(tgt), 0.0f, 1.0f);
                ImGui::TextColored(done ? ImVec4(0.34f, 0.96f, 0.46f, 1.0f) : ImVec4(0.94f, 0.90f, 0.78f, 1.0f),
                                   "%s %s (%d/%d)", done ? "✓" : "•", o.description.c_str(),
                                   done ? tgt : o.current, tgt);
                ImVec2 b0 = ImGui::GetCursorScreenPos();
                ImVec2 b1{b0.x + iw, b0.y + 7.0f};
                DrawDialogueGlossyBar(qdl, b0, b1, ratio,
                                      done ? IM_COL32(58, 212, 84, 255) : IM_COL32(62, 168, 236, 255),
                                      done ? IM_COL32(26, 126, 42, 255) : IM_COL32(28, 92, 152, 255),
                                      "");
                ImGui::Dummy(ImVec2(iw, 10.0f));
            }
        }

        if (q.reqLevel > 0) {
            ImGui::TextColored(ImVec4(0.86f, 0.76f, 0.52f, 1.0f), "接取等级: Lv.%d", q.reqLevel);
        }
        if (!q.prereqQuestId.empty()) {
            std::string preTitle = q.prereqQuestId;
            for (const auto& oq : sim.quests()) {
                if (oq.id == q.prereqQuestId) { preTitle = oq.title; break; }
            }
            ImGui::TextColored(ImVec4(0.86f, 0.76f, 0.52f, 1.0f), "前置任务: %s", preTitle.c_str());
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "任务赏金: +%d 金币", q.rewardGold);
        ImGui::SameLine(0.0f, 12.0f);
        ImGui::TextColored(ImVec4(0.80f, 0.56f, 1.0f, 1.0f), "经验: +%d", q.rewardExp);
        if (q.rewardSkillPoints > 0) {
            ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.40f, 1.0f), "技能点: +%d", q.rewardSkillPoints);
        }
        if (q.rewardTalentPoints > 0) {
            ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.40f, 1.0f), "天赋点: +%d", q.rewardTalentPoints);
        }
        if (!q.rewardRepFaction.empty() && q.rewardRepAmount > 0) {
            const auto* fp = sim.objectDB().getFactionById(ProtoId(q.rewardRepFaction));
            std::string fn = fp ? sim.objectDB().stringTable().lookup(fp->nameKey) : q.rewardRepFaction;
            ImGui::TextColored(ImVec4(0.56f, 0.86f, 0.98f, 1.0f), "声望奖励: %s +%d", fn.c_str(), q.rewardRepAmount);
        }
        for (const auto& ri : q.rewardItems) {
            if (ri.itemId.empty()) continue;
            const auto* ip = sim.objectDB().getItemById(ProtoId(ri.itemId));
            std::string nm = ip ? sim.objectDB().stringTable().lookup(ip->nameKey) : ri.itemId;
            Color4 rc = ItemRarityColor(ip ? ip->rarity : ItemRarity::Uncommon);
            ImGui::TextColored(ImVec4(rc.r, rc.g, rc.b, 1.0f), "◆ 物品奖励: %s ×%d", nm.c_str(), ri.count);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    (void)dl;
}

} // namespace

void DrawWowDialogueWindow(WowDialogueWindowState& state,
                           SimWorld& sim,
                           SceneRenderer& renderer,
                           AudioEngine& audio,
                           float animTimeSec) {
    const DialogueNodeDef* dnode = sim.currentDialogueNode();
    if (!dnode) return;

    const ActiveDialogueSession& sess = sim.activeDialogue();
    const DialogueTreeDef* tree = FindDialogueTree(sim, sess.dialogueId);
    const auto heroViewOpt = sess.hero.valid() ? sim.inspectUnit(sess.hero) : std::nullopt;

    // Reset focused choice preview when entering a new dialogue or node
    if (state.lastDialogueId != sess.dialogueId || state.lastNodeId != sess.currentNodeId) {
        state.lastDialogueId = sess.dialogueId;
        state.lastNodeId = sess.currentNodeId;
        state.focusedChoiceIdx = 0;
        for (int i = 0; i < static_cast<int>(dnode->choices.size()); ++i) {
            auto k = ClassifyChoice(dnode->choices[static_cast<std::size_t>(i)]);
            if (k == DialogueChoiceKind::CompleteQuest || k == DialogueChoiceKind::GrantQuest || k == DialogueChoiceKind::GiftReward) {
                state.focusedChoiceIdx = i;
                break;
            }
        }
    }
    if (!dnode->choices.empty()) {
        state.focusedChoiceIdx = std::clamp(state.focusedChoiceIdx, 0, static_cast<int>(dnode->choices.size()) - 1);
    } else {
        state.focusedChoiceIdx = -1;
    }

    // Determine overall NPC banner quest crest (! / ? / Gift)
    bool hasTurnIn = false;
    bool hasGrant = false;
    bool hasGift = false;
    for (const auto& ch : dnode->choices) {
        bool avail = sim.isDialogueChoiceAvailable(ch, sess.hero);
        if (!ch.completeQuestId.empty() && avail) hasTurnIn = true;
        if (!ch.grantQuestId.empty() && avail) hasGrant = true;
        if ((!ch.giveItemId.empty() || ch.rewardGold > 0) && avail) hasGift = true;
    }

    ImVec2 vpCenter = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(vpCenter, ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(820.0f, 520.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(700.0f, 440.0f), ImVec2(1140.0f, 760.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.064f, 0.056f, 0.050f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.78f, 0.61f, 0.29f, 0.94f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    bool openFlag = true;
    std::string winTitle = std::format("艾泽拉斯对话卷轴 — {}###WowNpcDialogueWin",
                                       dnode->speaker.empty() ? (tree ? tree->npcName : "NPC") : dnode->speaker);
    if (!ImGui::Begin(winTitle.c_str(), &openFlag, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        if (!openFlag) sim.closeDialogue();
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();
    const bool winFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

    // =========================================================================
    // 1. TOP ORNATE NPC PORTRAIT MEDALLION BANNER
    // =========================================================================
    {
        ImVec2 h0 = ImGui::GetCursorScreenPos();
        float hw = ImGui::GetContentRegionAvail().x;
        float hh = 68.0f;
        ImVec2 h1{h0.x + hw, h0.y + hh};
        DrawDialogueBannerFrame(wdl, h0, h1, 6.0f);

        // Left circular HD NPC portrait medallion with quest glow ring
        ImVec2 medC{h0.x + 34.0f, h0.y + hh * 0.5f};
        if (hasTurnIn || hasGrant) {
            float p = 0.5f + 0.5f * std::sin(animTimeSec * 3.8f);
            ImU32 glowCol = hasTurnIn
                ? IM_COL32(92, 245, 118, static_cast<int>(70.0f + 100.0f * p))
                : IM_COL32(255, 214, 68, static_cast<int>(70.0f + 100.0f * p));
            wdl->AddCircle(medC, 27.5f, glowCol, 32, 2.2f);
        }
        wdl->AddCircleFilled(medC, 24.5f, IM_COL32(16, 13, 11, 250), 32);
        std::string portKey = ResolveNpcPortraitKey(sess, *dnode, tree, sim);
        auto portTex = renderer.getHdPortraitTexture(portKey);
        if (!portTex) portTex = renderer.getHdPortraitTexture("hero");
        if (portTex) {
            wdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(portTex)),
                                 {medC.x - 21.5f, medC.y - 21.5f}, {medC.x + 21.5f, medC.y + 21.5f},
                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 21.5f);
        }
        wdl->AddCircle(medC, 24.5f, IM_COL32(226, 182, 84, 255), 32, 2.2f);

        // Mini quest emblem pinned at bottom-right of NPC portrait
        if (hasTurnIn || hasGrant) {
            ImVec2 qc{medC.x + 17.0f, medC.y + 17.0f};
            wdl->AddCircleFilled(qc, 9.5f, hasTurnIn ? IM_COL32(22, 74, 34, 250) : IM_COL32(82, 54, 12, 250), 16);
            wdl->AddCircle(qc, 9.5f, IM_COL32(255, 224, 78, 255), 16, 1.5f);
            const char* qg = hasTurnIn ? "?" : "!";
            ImVec2 qgs = ImGui::CalcTextSize(qg);
            wdl->AddText({qc.x - qgs.x * 0.5f, qc.y - qgs.y * 0.5f - 0.5f}, IM_COL32(255, 232, 92, 255), qg);
        }

        // Speaker title & dialogue metadata
        const std::string& spkName = dnode->speaker.empty() ? (tree ? tree->npcName : std::string("神秘人物")) : dnode->speaker;
        ImGui::SetCursorScreenPos({h0.x + 70.0f, h0.y + 9.0f});
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "%s", spkName.c_str());
        if (tree && !tree->npcName.empty() && tree->npcName != spkName) {
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(ImVec4(0.78f, 0.74f, 0.62f, 1.0f), "· %s", tree->npcName.c_str());
        }

        ImGui::SetCursorScreenPos({h0.x + 70.0f, h0.y + 35.0f});
        if (heroViewOpt) {
            ImGui::TextColored(ImVec4(0.76f, 0.88f, 0.98f, 1.0f), "对话英雄: %s (Lv.%d · 金币 %d)",
                               heroViewOpt->displayName.c_str(), heroViewOpt->heroLevel, sim.getGold(heroViewOpt->owner));
        } else {
            ImGui::TextDisabled("当前未绑定特定英雄 (按数字键 1~9 快捷选择回应 · ESC 退出对话)");
        }

        // Right-side Quest / Reward Status Medallion
        ImVec2 st0{h1.x - 184.0f, h0.y + 10.0f};
        ImVec2 st1{h1.x - 10.0f, h1.y - 10.0f};
        ImU32 badgeTop = hasTurnIn ? IM_COL32(26, 72, 36, 240)
                       : (hasGrant ? IM_COL32(78, 54, 16, 240)
                                   : (hasGift ? IM_COL32(58, 28, 76, 240) : IM_COL32(34, 28, 22, 235)));
        ImU32 badgeBot = hasTurnIn ? IM_COL32(14, 42, 20, 248)
                       : (hasGrant ? IM_COL32(42, 28, 9, 248)
                                   : (hasGift ? IM_COL32(32, 14, 46, 248) : IM_COL32(18, 15, 13, 245)));
        ImU32 badgeBd  = hasTurnIn ? IM_COL32(96, 245, 120, 250)
                       : (hasGrant ? IM_COL32(252, 214, 78, 250)
                                   : (hasGift ? IM_COL32(214, 148, 255, 245) : IM_COL32(146, 118, 66, 210)));
        wdl->AddRectFilledMultiColor(st0, st1, badgeTop, badgeTop, badgeBot, badgeBot);
        wdl->AddRect(st0, st1, badgeBd, 5.0f, 0, 1.5f);

        const char* topLbl = hasTurnIn ? "? 可交付任务"
                           : (hasGrant ? "! 可接取任务"
                                       : (hasGift ? "★ 补给与赠礼" : "✦ 人物对话"));
        std::string botLbl = std::format("共 {} 个对话分支", dnode->choices.size());
        ImVec2 t1 = ImGui::CalcTextSize(topLbl);
        ImVec2 t2 = ImGui::CalcTextSize(botLbl.c_str());
        wdl->AddText({st0.x + ((st1.x - st0.x) - t1.x) * 0.5f, st0.y + 6.0f}, badgeBd, topLbl);
        wdl->AddText({st0.x + ((st1.x - st0.x) - t2.x) * 0.5f, st0.y + 26.0f}, IM_COL32(218, 208, 184, 220), botLbl.c_str());

        ImGui::SetCursorScreenPos({h0.x, h1.y + 8.0f});
    }

    // =========================================================================
    // 2. DUAL-PAGE PARCHMENT TOME (LEFT DIALOGUE & CHOICES | SPINE | RIGHT PREVIEW)
    // =========================================================================
    const float bookH = std::max(340.0f, ImGui::GetContentRegionAvail().y);
    const float bookW = ImGui::GetContentRegionAvail().x;
    const float spineW = 12.0f;
    const float leftW = std::floor((bookW - spineW) * 0.57f);
    const float rightW = std::max(260.0f, bookW - leftW - spineW);

    int triggeredChoiceIdx = -1;

    // ---- LEFT PAGE: SPEECH PARCHMENT + BRANCH CHOICE CARDS ----
    ImGui::BeginChild("WowDlgLeftPage", ImVec2(leftW, bookH), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* ldl = ImGui::GetWindowDrawList();
        ImVec2 lp0 = ImGui::GetWindowPos();
        ImVec2 lp1{lp0.x + leftW, lp0.y + bookH};
        DrawDialogueParchmentPage(ldl, lp0, lp1, true);

        // 2A. NPC Speech Parchment Box
        const float speechH = std::clamp(bookH * 0.34f, 108.0f, 148.0f);
        ImGui::SetCursorScreenPos({lp0.x + 12.0f, lp0.y + 10.0f});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.09f, 0.07f, 0.72f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.68f, 0.54f, 0.26f, 0.72f));
        ImGui::BeginChild("WowDlgSpeechBox", ImVec2(leftW - 24.0f, speechH), true);
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.96f, 0.92f, 0.80f, 1.0f));
            ImGui::TextWrapped("“%s”", dnode->bodyText.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor(2);

        const float listTopY = lp0.y + 18.0f + speechH;
        ldl->AddLine({lp0.x + 12.0f, listTopY}, {lp1.x - 12.0f, listTopY}, IM_COL32(178, 142, 68, 145), 1.1f);

        ImGui::SetCursorScreenPos({lp0.x + 12.0f, listTopY + 7.0f});
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.34f, 1.0f), "✦ 选择你的回应");
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextDisabled("(悬停可在右侧预览任务与奖励 · 数字键 1~9 快捷回应)");

        // 2B. Scrollable Branch Choice Cards
        ImGui::SetCursorScreenPos({lp0.x + 10.0f, listTopY + 30.0f});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::BeginChild("WowDlgChoicesScroll", ImVec2(leftW - 20.0f, std::max(140.0f, lp1.y - (listTopY + 38.0f))), false);
        {
            ImDrawList* cdl = ImGui::GetWindowDrawList();
            const float cw = ImGui::GetContentRegionAvail().x;

            for (int ci = 0; ci < static_cast<int>(dnode->choices.size()); ++ci) {
                const auto& ch = dnode->choices[static_cast<std::size_t>(ci)];
                const bool avail = sim.isDialogueChoiceAvailable(ch, sess.hero);
                const auto kind = ClassifyChoice(ch);
                const ConditionEval cev = EvaluateChoiceConditions(ch, sim, sess.hero);

                // Build compact tag summary line (conditions + action/reward pills)
                struct PillTag {
                    std::string text;
                    ImU32 bg;
                    ImU32 border;
                    ImU32 fg;
                };
                std::vector<PillTag> pills;
                if (cev.levelReq) {
                    pills.push_back({
                        std::format("{} 需Lv.{}", cev.levelOk ? "✓" : "✕", ch.reqHeroLevel),
                        cev.levelOk ? IM_COL32(22, 62, 30, 225) : IM_COL32(76, 20, 20, 230),
                        cev.levelOk ? IM_COL32(82, 228, 108, 225) : IM_COL32(238, 76, 68, 235),
                        cev.levelOk ? IM_COL32(138, 250, 158, 255) : IM_COL32(255, 134, 126, 255)
                    });
                }
                if (cev.itemReq) {
                    pills.push_back({
                        std::format("{} 物品:{}", cev.itemOk ? "✓" : "✕", cev.reqItemName),
                        cev.itemOk ? IM_COL32(22, 62, 30, 225) : IM_COL32(76, 20, 20, 230),
                        cev.itemOk ? IM_COL32(82, 228, 108, 225) : IM_COL32(238, 76, 68, 235),
                        cev.itemOk ? IM_COL32(138, 250, 158, 255) : IM_COL32(255, 134, 126, 255)
                    });
                }
                if (cev.questReq) {
                    pills.push_back({
                        std::format("{} 任务:{}", cev.questOk ? "✓" : "✕", cev.reqQuestTitle),
                        cev.questOk ? IM_COL32(22, 56, 78, 225) : IM_COL32(76, 20, 20, 230),
                        cev.questOk ? IM_COL32(96, 198, 255, 225) : IM_COL32(238, 76, 68, 235),
                        cev.questOk ? IM_COL32(168, 226, 255, 255) : IM_COL32(255, 134, 126, 255)
                    });
                }
                if (!ch.grantQuestId.empty()) {
                    pills.push_back({"! 接取任务", IM_COL32(76, 52, 14, 230), IM_COL32(252, 212, 74, 235), IM_COL32(255, 232, 118, 255)});
                }
                if (!ch.completeQuestId.empty()) {
                    pills.push_back({"? 交付任务", IM_COL32(24, 72, 36, 230), IM_COL32(96, 242, 118, 235), IM_COL32(146, 255, 162, 255)});
                }
                if (!ch.giveItemId.empty()) {
                    const auto* ip = sim.objectDB().getItemById(ProtoId(ch.giveItemId));
                    std::string iName = ip ? sim.objectDB().stringTable().lookup(ip->nameKey) : ch.giveItemId;
                    ItemRarity rar = ip ? ip->rarity : ItemRarity::Uncommon;
                    pills.push_back({
                        std::format("赠: {}", iName),
                        IM_COL32(34, 24, 44, 230),
                        DialogueRarityU32(rar, 235),
                        DialogueRarityU32(rar, 255)
                    });
                }
                if (ch.rewardGold > 0) {
                    pills.push_back({
                        std::format("+{} 金币", ch.rewardGold),
                        IM_COL32(66, 48, 14, 230),
                        IM_COL32(242, 196, 72, 235),
                        IM_COL32(255, 226, 92, 255)
                    });
                }

                const float chH = pills.empty() ? 42.0f : 60.0f;
                const bool isFocused = (state.focusedChoiceIdx == ci);

                ImGui::PushID(9600 + ci);
                ImVec2 c0 = ImGui::GetCursorScreenPos();
                ImVec2 c1{c0.x + cw, c0.y + chH};
                bool clicked = ImGui::InvisibleButton("##dlgChoiceCard", ImVec2(cw, chH));
                bool hov = ImGui::IsItemHovered();
                ImGui::PopID();

                if (hov) state.focusedChoiceIdx = ci;

                ImU32 topBg = !avail ? IM_COL32(34, 18, 18, 215)
                            : (hov ? IM_COL32(68, 50, 22, 244)
                                   : (isFocused ? IM_COL32(48, 36, 18, 238) : IM_COL32(24, 20, 16, 230)));
                ImU32 botBg = !avail ? IM_COL32(22, 12, 12, 228)
                            : (hov ? IM_COL32(42, 30, 14, 248)
                                   : (isFocused ? IM_COL32(30, 22, 12, 244) : IM_COL32(15, 13, 11, 240)));
                cdl->AddRectFilledMultiColor(c0, c1, topBg, topBg, botBg, botBg);

                ImU32 bdCol = !avail ? IM_COL32(168, 56, 52, 205)
                            : (hov ? IM_COL32(255, 222, 102, 255)
                                   : (isFocused ? IM_COL32(218, 178, 82, 235) : IM_COL32(118, 94, 52, 180)));
                cdl->AddRect(c0, c1, bdCol, 5.0f, 0, (hov || isFocused) ? 1.7f : 1.15f);

                DrawChoiceBadge(cdl, {c0.x + 22.0f, c0.y + chH * 0.5f}, 12.5f, kind, avail, animTimeSec);

                const float tx = c0.x + 44.0f;
                cdl->PushClipRect({tx, c0.y + 3.0f}, {c1.x - 8.0f, c1.y - 3.0f}, true);

                // Line 1: Hotkey number + choice label
                std::string numTag = std::format("[{}]", ci + 1);
                ImU32 numCol = avail ? IM_COL32(252, 214, 92, 245) : IM_COL32(168, 110, 106, 210);
                cdl->AddText({tx, c0.y + (pills.empty() ? 12.0f : 8.0f)}, numCol, numTag.c_str());
                float nw = ImGui::CalcTextSize(numTag.c_str()).x + 6.0f;
                ImU32 txtCol = !avail ? IM_COL32(162, 132, 128, 215)
                             : (hov ? IM_COL32(255, 248, 218, 255) : IM_COL32(242, 234, 208, 248));
                cdl->AddText({tx + nw, c0.y + (pills.empty() ? 12.0f : 8.0f)}, txtCol, ch.text.c_str());

                // Line 2: Compact condition & reward highlight pills
                if (!pills.empty()) {
                    float px = tx;
                    float py = c0.y + 32.0f;
                    for (const auto& pt : pills) {
                        ImVec2 tsz = ImGui::CalcTextSize(pt.text.c_str());
                        float pw = tsz.x + 12.0f;
                        if (px + pw > c1.x - 6.0f) break;
                        cdl->AddRectFilled({px, py}, {px + pw, py + 20.0f}, pt.bg, 3.5f);
                        cdl->AddRect({px, py}, {px + pw, py + 20.0f}, pt.border, 3.5f, 0, 1.0f);
                        cdl->AddText({px + 6.0f, py + 1.5f}, pt.fg, pt.text.c_str());
                        px += pw + 5.0f;
                    }
                }
                cdl->PopClipRect();

                if (clicked && avail) {
                    triggeredChoiceIdx = ci;
                }
                ImGui::Dummy(ImVec2(0.0f, 3.0f));
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();

    // ---- CENTER GILDED BOOK SPINE ----
    ImGui::SameLine(0.0f, 0.0f);
    {
        ImVec2 sp0 = ImGui::GetCursorScreenPos();
        ImVec2 sp1{sp0.x + spineW, sp0.y + bookH};
        wdl->AddRectFilledMultiColor(sp0, sp1,
                                     IM_COL32(14, 11, 9, 255), IM_COL32(38, 28, 16, 255),
                                     IM_COL32(14, 11, 9, 255), IM_COL32(38, 28, 16, 255));
        float cx = sp0.x + spineW * 0.5f;
        wdl->AddLine({cx, sp0.y + 10.0f}, {cx, sp1.y - 10.0f}, IM_COL32(204, 162, 74, 185), 1.6f);
        for (int b = 0; b < 4; ++b) {
            float by = sp0.y + bookH * (0.20f + b * 0.20f);
            wdl->AddCircleFilled({cx, by}, 3.2f, IM_COL32(218, 176, 82, 235), 10);
        }
        ImGui::Dummy(ImVec2(spineW, bookH));
    }

    // ---- RIGHT PAGE: QUEST ACCEPT / TURN-IN, REWARDS & CONDITIONS PREVIEW ----
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::BeginChild("WowDlgRightPage", ImVec2(rightW, bookH), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* rdl = ImGui::GetWindowDrawList();
        ImVec2 rp0 = ImGui::GetWindowPos();
        ImVec2 rp1{rp0.x + rightW, rp0.y + bookH};
        DrawDialogueParchmentPage(rdl, rp0, rp1, false);

        ImGui::SetCursorScreenPos({rp0.x + 12.0f, rp0.y + 10.0f});
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "❖ 分支详情 · 任务与赏金预览");
        rdl->AddLine({rp0.x + 10.0f, rp0.y + 33.0f}, {rp1.x - 10.0f, rp0.y + 33.0f}, IM_COL32(178, 142, 68, 145), 1.1f);

        ImGui::SetCursorScreenPos({rp0.x + 12.0f, rp0.y + 40.0f});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::BeginChild("WowDlgPreviewScroll", ImVec2(rightW - 24.0f, std::max(180.0f, bookH - 50.0f)), false);
        {
            const float pw = ImGui::GetContentRegionAvail().x;
            if (state.focusedChoiceIdx >= 0 && state.focusedChoiceIdx < static_cast<int>(dnode->choices.size())) {
                const auto& ch = dnode->choices[static_cast<std::size_t>(state.focusedChoiceIdx)];
                const bool avail = sim.isDialogueChoiceAvailable(ch, sess.hero);
                const ConditionEval cev = EvaluateChoiceConditions(ch, sim, sess.hero);
                bool showedAnySection = false;

                // 3A. Conditions Checklist (if any)
                if (cev.hasAny) {
                    showedAnySection = true;
                    ImGui::TextColored(avail ? ImVec4(0.32f, 0.96f, 0.44f, 1.0f) : ImVec4(1.0f, 0.38f, 0.34f, 1.0f),
                                       avail ? "✓ 触发条件 (已全部满足)" : "✕ 触发条件 (尚未满足)");
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.09f, 0.07f, 0.74f));
                    ImGui::BeginChild("##DlgCondBox", ImVec2(pw, 0.0f),
                                      ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
                    if (cev.levelReq) {
                        ImGui::TextColored(cev.levelOk ? ImVec4(0.32f, 0.96f, 0.44f, 1.0f) : ImVec4(1.0f, 0.36f, 0.32f, 1.0f),
                                           "%s 英雄等级 >= Lv.%d  (当前: Lv.%d)",
                                           cev.levelOk ? "✓" : "✕", ch.reqHeroLevel, cev.curLevel);
                    }
                    if (cev.itemReq) {
                        ImGui::TextColored(cev.itemOk ? ImVec4(0.32f, 0.96f, 0.44f, 1.0f) : ImVec4(1.0f, 0.36f, 0.32f, 1.0f),
                                           "%s 携带物品: %s  (%s)",
                                           cev.itemOk ? "✓" : "✕", cev.reqItemName.c_str(), cev.itemOk ? "已拥有" : "背包未找到");
                    }
                    if (cev.questReq) {
                        ImGui::TextColored(cev.questOk ? ImVec4(0.32f, 0.96f, 0.44f, 1.0f) : ImVec4(1.0f, 0.36f, 0.32f, 1.0f),
                                           "%s 前置任务: %s%s",
                                           cev.questOk ? "✓" : "✕", cev.reqQuestTitle.c_str(),
                                           cev.questMustBeCompleted ? (cev.questFoundCompleted ? " (已完成)" : " (需先完成)") : " (已开启)");
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                    ImGui::Spacing();
                }

                // 3B. Quest Grant Preview
                if (!ch.grantQuestId.empty()) {
                    showedAnySection = true;
                    if (const QuestDef* gq = FindQuestDef(sim, ch.grantQuestId)) {
                        DrawQuestPreviewCard(rdl, sim, *gq, "! 即将接取任务", ImVec4(1.0f, 0.84f, 0.28f, 1.0f), pw);
                    } else {
                        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.28f, 1.0f), "! 将接取任务 ID: %s", ch.grantQuestId.c_str());
                    }
                    ImGui::Spacing();
                }

                // 3C. Quest Turn-In / Complete Preview
                if (!ch.completeQuestId.empty()) {
                    showedAnySection = true;
                    if (const QuestDef* cq = FindQuestDef(sim, ch.completeQuestId)) {
                        DrawQuestPreviewCard(rdl, sim, *cq, "? 即将交付并完成任务", ImVec4(0.32f, 0.96f, 0.44f, 1.0f), pw);
                    } else {
                        ImGui::TextColored(ImVec4(0.32f, 0.96f, 0.44f, 1.0f), "? 将交付任务 ID: %s", ch.completeQuestId.c_str());
                    }
                    ImGui::Spacing();
                } else if (!ch.reqQuestId.empty() && ch.grantQuestId != ch.reqQuestId) {
                    showedAnySection = true;
                    if (const QuestDef* rq = FindQuestDef(sim, ch.reqQuestId)) {
                        DrawQuestPreviewCard(rdl, sim, *rq, "❖ 关联任务进度", ImVec4(0.45f, 0.82f, 1.0f, 1.0f), pw);
                        ImGui::Spacing();
                    }
                }

                // 3D. Direct Dialogue Item & Gold Rewards
                if (!ch.giveItemId.empty() || ch.rewardGold > 0) {
                    showedAnySection = true;
                    ImGui::TextColored(ImVec4(0.86f, 0.64f, 1.0f, 1.0f), "★ 对话即时奖励与补给");

                    if (!ch.giveItemId.empty()) {
                        const auto* ip = sim.objectDB().getItemById(ProtoId(ch.giveItemId));
                        ImDrawList* pdl = ImGui::GetWindowDrawList();
                        ImVec2 i0 = ImGui::GetCursorScreenPos();
                        const float iH = 58.0f;
                        ImVec2 i1{i0.x + pw, i0.y + iH};
                        ImGui::InvisibleButton("##dlgGiftItemPreview", ImVec2(pw, iH));
                        bool iHov = ImGui::IsItemHovered();

                        pdl->AddRectFilled(i0, i1, iHov ? IM_COL32(42, 33, 24, 242) : IM_COL32(22, 18, 15, 235), 5.0f);
                        ItemRarity rar = ip ? ip->rarity : ItemRarity::Uncommon;
                        pdl->AddRect(i0, i1, iHov ? IM_COL32(252, 218, 108, 255) : DialogueRarityU32(rar, 225), 5.0f, 0, iHov ? 1.6f : 1.2f);

                        const float icSz = 42.0f;
                        ImVec2 ic0{i0.x + 8.0f, i0.y + (iH - icSz) * 0.5f};
                        ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                        pdl->AddRectFilled(ic0, ic1, IM_COL32(12, 10, 9, 248), 4.0f);
                        auto tex = renderer.getHdItemIconTexture(ch.giveItemId);
                        if (tex) {
                            pdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                                 {ic0.x + 1.5f, ic0.y + 1.5f}, {ic1.x - 1.5f, ic1.y - 1.5f},
                                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
                        }
                        pdl->AddRect(ic0, ic1, DialogueRarityU32(rar, 255), 4.0f, 0, 1.5f);

                        std::string iName = ip ? sim.objectDB().stringTable().lookup(ip->nameKey) : ch.giveItemId;
                        std::string iSub = ip
                            ? std::format("[{}] 装等 {} · 悬停查看详情", ItemRarityNameZh(ip->rarity), ip->itemLevel)
                            : "对话赠礼道具";
                        pdl->AddText({ic1.x + 10.0f, i0.y + 9.0f}, DialogueRarityU32(rar, 255), iName.c_str());
                        pdl->AddText({ic1.x + 10.0f, i0.y + 30.0f}, IM_COL32(192, 182, 156, 220), iSub.c_str());

                        if (iHov && ip) {
                            ItemSlotView pv = BuildDialogueItemPreview(*ip, sim.objectDB());
                            if (heroViewOpt) {
                                DrawWowItemTooltip(pv, *heroViewOpt, sim.objectDB(), renderer, -1, true, 0);
                            } else {
                                UnitInspectorView dummyHero;
                                DrawWowItemTooltip(pv, dummyHero, sim.objectDB(), renderer, -1, false, 0);
                            }
                        }
                        ImGui::Dummy(ImVec2(0.0f, 4.0f));
                    }

                    if (ch.rewardGold > 0) {
                        ImDrawList* pdl = ImGui::GetWindowDrawList();
                        ImVec2 g0 = ImGui::GetCursorScreenPos();
                        const float gH = 42.0f;
                        ImVec2 g1{g0.x + pw, g0.y + gH};
                        pdl->AddRectFilledMultiColor(g0, g1,
                                                     IM_COL32(62, 46, 16, 235), IM_COL32(42, 30, 12, 235),
                                                     IM_COL32(28, 20, 9, 245),  IM_COL32(20, 15, 8, 245));
                        pdl->AddRect(g0, g1, IM_COL32(236, 192, 82, 240), 5.0f, 0, 1.3f);
                        pdl->AddCircleFilled({g0.x + 22.0f, g0.y + gH * 0.5f}, 11.0f, IM_COL32(246, 198, 48, 255), 18);
                        pdl->AddText({g0.x + 15.5f, g0.y + gH * 0.5f - 8.0f}, IM_COL32(42, 24, 4, 255), "金");
                        std::string gTxt = std::format("+{} 金币赏赐", ch.rewardGold);
                        pdl->AddText({g0.x + 42.0f, g0.y + 12.0f}, IM_COL32(255, 224, 86, 255), gTxt.c_str());
                        ImGui::Dummy(ImVec2(pw, gH + 4.0f));
                    }
                }

                // 3E. Fallback Branch Info when plain conversation/close option is focused
                if (!showedAnySection) {
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.09f, 0.07f, 0.72f));
                    ImGui::BeginChild("##DlgPlainPreview", ImVec2(pw, 0.0f),
                                      ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
                    if (!ch.nextNodeId.empty()) {
                        ImGui::TextColored(ImVec4(0.45f, 0.82f, 1.0f, 1.0f), "» 继续深入对话");
                        ImGui::TextWrapped("选择此项将继续推进与 %s 的后续剧情对话（目标节点: %s）。",
                                           dnode->speaker.c_str(), ch.nextNodeId.c_str());
                    } else {
                        ImGui::TextColored(ImVec4(0.86f, 0.80f, 0.64f, 1.0f), "· 结束本次交谈");
                        ImGui::TextWrapped("选择此项将礼貌告别并关闭对话卷轴。可随时再次与 %s 交谈。",
                                           dnode->speaker.c_str());
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();

    // Numeric Hotkeys 1..9 when dialogue window is focused and user is not typing in a text box
    if (winFocused && !ImGui::GetIO().WantTextInput && triggeredChoiceIdx < 0) {
        int maxKeys = std::min(9, static_cast<int>(dnode->choices.size()));
        for (int k = 0; k < maxKeys; ++k) {
            ImGuiKey key = static_cast<ImGuiKey>(ImGuiKey_1 + k);
            if (ImGui::IsKeyPressed(key)) {
                if (sim.isDialogueChoiceAvailable(dnode->choices[static_cast<std::size_t>(k)], sess.hero)) {
                    triggeredChoiceIdx = k;
                }
                break;
            }
        }
    }

    if (triggeredChoiceIdx >= 0 && triggeredChoiceIdx < static_cast<int>(dnode->choices.size())) {
        const auto& ch = dnode->choices[static_cast<std::size_t>(triggeredChoiceIdx)];
        SimCommand cmd;
        cmd.tick = sim.currentTick();
        cmd.player = sim.getUnitOwner(sess.hero) > 0 ? sim.getUnitOwner(sess.hero) : 1;
        cmd.kind = SimCommandKind::DialogueChoice;
        cmd.slotIndex = triggeredChoiceIdx;
        sim.submitCommand(std::move(cmd));

        if (!ch.grantQuestId.empty() || !ch.completeQuestId.empty()) {
            audio.playSfx("sfx.levelup", 0.80f);
        } else if (ch.rewardGold > 0 || !ch.giveItemId.empty()) {
            audio.playSfx("sfx.gold", 0.80f);
        } else {
            audio.playSfx("sfx.click", 0.78f);
        }
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);

    if (!openFlag) {
        sim.closeDialogue();
    }
}

} // namespace wce
