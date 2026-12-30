#pragma once

#include "CoreBase/Math.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wce {

// 任务目标类型：决定目标进度如何推进。
// Manual 由脚本 Engine.UpdateQuestObjective 推进；其余类型由玩法事件自动推进。
enum class QuestObjectiveType : uint8_t {
    Manual = 0,   // 脚本/手动推进
    Kill,         // 击杀单位：targetId = 单位原型 ID（留空 = 任意敌方单位）
    Collect,      // 获得物品：targetId = 物品 ID
    VisitRegion,  // 英雄进入区域：targetId = 区域 ID
    TalkTo        // 与 NPC 对话：targetId = 对话树 ID（留空 = 任意对话）
};

inline const char* QuestObjectiveTypeKey(QuestObjectiveType t) noexcept {
    switch (t) {
        case QuestObjectiveType::Kill: return "kill";
        case QuestObjectiveType::Collect: return "collect";
        case QuestObjectiveType::VisitRegion: return "visit";
        case QuestObjectiveType::TalkTo: return "talk";
        default: return "manual";
    }
}

inline QuestObjectiveType QuestObjectiveTypeFromKey(std::string_view s) noexcept {
    if (s == "kill") return QuestObjectiveType::Kill;
    if (s == "collect") return QuestObjectiveType::Collect;
    if (s == "visit") return QuestObjectiveType::VisitRegion;
    if (s == "talk") return QuestObjectiveType::TalkTo;
    return QuestObjectiveType::Manual;
}

struct QuestObjective {
    std::string description;
    int32_t current = 0;
    int32_t target = 1;
    bool completed = false;
    QuestObjectiveType type = QuestObjectiveType::Manual;
    std::string targetId; // Kill: protoId, Collect: itemId, VisitRegion: regionId, TalkTo: dialogueId
};

struct QuestRewardItem {
    std::string itemId;
    int32_t count = 1;
};

struct QuestDef {
    std::string id;
    std::string title;
    std::string description;
    bool primary = true;
    bool discovered = true;
    bool completed = false;
    bool failed = false;
    int32_t rewardGold = 250;
    int32_t rewardExp = 150;
    std::vector<QuestObjective> objectives;
    // ---- 以下字段追加在末尾，保持既有聚合初始化与旧地图数据兼容 ----
    int32_t reqLevel = 0;                  // 接取所需英雄等级（0 = 无限制）
    std::string prereqQuestId;             // 前置任务 ID（需已完成）
    bool repeatable = false;               // 完成后可重复接取
    bool requireTurnIn = false;            // 目标完成后需向 NPC 交付才结算奖励（否则目标完成自动完成）
    std::vector<QuestRewardItem> rewardItems; // 额外物品奖励
    int32_t rewardSkillPoints = 0;         // 额外技能点奖励
    int32_t rewardTalentPoints = 0;        // 额外天赋点奖励
    // v37: 声望奖励
    std::string rewardRepFaction;          // 声望阵营 id（空 = 无）
    int32_t rewardRepAmount = 0;           // 声望增减量

    bool allObjectivesCompleted() const noexcept {
        if (objectives.empty()) return false;
        for (const auto& o : objectives) {
            if (!o.completed) return false;
        }
        return true;
    }
    // 已接取、未结束，且目标全部完成（或没有目标）时可交付。
    bool readyToTurnIn() const noexcept {
        return discovered && !completed && !failed && (objectives.empty() || allObjectivesCompleted());
    }
};

struct CinematicKeyframe {
    float timeSec = 0.0f;
    Vec3 cameraTarget{16.0f, 0.0f, 16.0f};
    float distance = 18.0f;
    float yaw = 0.0f;
    float pitch = 0.72f;
    std::string speaker;
    std::string subtitle;
    float fovDeg = 45.0f;           // <= 0 means inherit camera default (no FOV override)
    float rollDeg = 0.0f;
    float subtitleDuration = 0.0f;  // 0 = show until next keyframe; >0 = explicit duration in seconds
    float easeMode = 1.0f;          // 0 = linear, 1 = smoothstep, 2 = cubic ease-in-out
};

struct CinematicTrackDef {
    std::string id;
    std::string name;
    std::vector<CinematicKeyframe> keyframes;
};

// Warcraft FDF-style Custom HUD/UI Canvas Widget
struct CustomUiWidgetDef {
    std::string id;
    std::string kind = "panel"; // "panel", "text", "bar", "button"
    std::string text;
    float normX = 0.02f;
    float normY = 0.14f;
    float normW = 0.22f;
    float normH = 0.06f;
    Color4 color{0.12f, 0.18f, 0.28f, 0.86f};
    float barValue = 1.0f;
    bool visible = true;
    std::string luaCallback;
    float fontSize = 0.0f; // 0 = default (16px)
    Color4 barColor{0.22f, 0.78f, 0.42f, 1.0f}; // foreground fill color for kind == "bar"
    std::string iconPath;                        // optional texture path for kind == "icon"
    std::string anchor = "top_left";             // top_left / top_center / top_right / center / bottom_left / bottom_center / bottom_right
    std::string eventTag;                        // tag passed in ctx.uiEventTag (and luaCallback fallback tag)
    std::string bindTarget = "none";             // "none", "hero_hp", "hero_mana", "wave_progress", "boss_hp"
    float normH2 = 0.0f;                         // reserved compat slot (unused)
};

struct ActiveCinematicState {
    bool active = false;
    std::string trackId;
    float elapsedSec = 0.0f;
    float durationSec = 0.0f;
    Vec3 currentTarget{16.0f, 0.0f, 16.0f};
    float currentDistance = 18.0f;
    float currentYaw = 0.0f;
    float currentPitch = 0.72f;
    std::string speaker;
    std::string subtitle;
    float currentFovDeg = 0.0f;   // 0 = no override
    float currentRollDeg = 0.0f;
    bool subtitleVisible = true;
};

} // namespace wce
