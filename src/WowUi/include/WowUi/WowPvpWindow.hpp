#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

namespace wce {

struct WowPvpWindowState {
    int modeIdx = 0;               // 0: 1v1, 1: 2v2, 2: 3v3
    int arenaMapIdx = 0;           // 0: 四柱对称, 1: 双桥高台, 2: 裂隙祭坛
    bool normalizeGear = true;     // 公平属性模板（Lv.60 + 86 装等职业套装 + 25% 韧性）
    int seed = 20261229;
    int activeTab = 0;             // 0: 竞技场与决斗, 1: PvP 套装奖励(T4/T5), 2: PvP 平衡调参
    int rewardTierIdx = 0;         // 0: T4 角斗士(传奇94), 1: T5 残酷角斗士(神话99)
    int rewardKindFilter = 0;      // 0: 全部, 1: 武器/副手, 2: 防具6件套
    int rewardArmorFilter = 0;     // 0: 本职业推荐, 1: 全部, 2: 板甲, 3: 锁甲, 4: 皮甲, 5: 布甲
};

// World of Warcraft style [Shift+H] Bronze-Gold PvP Arena & Duel Hall
// Shared by GameClient and WorldEditor PIE.
void DrawWowPvpWindow(bool* pOpen,
                      WowPvpWindowState& state,
                      int32_t localPlayerId,
                      EntityHandle localHero,
                      EntityHandle lockedTarget,
                      SimWorld& sim,
                      SceneRenderer& renderer,
                      AudioEngine& audio,
                      float animTimeSec);

// Active PvP Match / Duel HUD:
// - Preparing room countdown + Ready button
// - Active match top bar (Team scores, timer, Dampening bar, Shadow Sight timer, Trinket quick-cast)
// - Right-side Arena Enemy Frames (HP/Resource/Castbar/Trinket CD/DR; click to lock target)
// - Settling Scoreboard Modal (K/D, Damage, Objectives, Honor/Rating, Play Again / Leave)
void DrawWowPvpMatchHud(int32_t localPlayerId,
                        EntityHandle localHero,
                        EntityHandle* inOutLockedTarget,
                        SimWorld& sim,
                        SceneRenderer& renderer,
                        AudioEngine& audio,
                        float animTimeSec,
                        float viewportW,
                        float viewportH);

} // namespace wce
