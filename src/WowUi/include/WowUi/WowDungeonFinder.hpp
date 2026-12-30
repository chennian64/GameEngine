#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

namespace wce {

struct WowDungeonFinderState {
    int themeIdx = 1;                  // 0..12: 0血色修道院, 1熔火之心, 2冰冠堡垒, 3斯坦索姆, 4黑暗神殿, 5..12新增8大副本
    int level = 5;                     // 1..50 (副本等级 / 大秘境层数)
    int diffIdx = 1;                   // 0:普通, 1:英雄, 2:史诗, 3:大秘境(Mythic+)
    int syncedHeroLevel = 0;           // 最近一次跟随的英雄等级 (0 = 尚未同步)
    uint32_t affixes = Affix_Fortified;
    int seed = 20261225;
    int activeTab = 0;                 // 0: 随机副本与大秘境, 1: 平衡参数调优, 2: 经典技能装配
    int learnAbilityIdx = 0;
    char abilitySearchBuf[64] = "";
};

// World of Warcraft style [D] Bronze-Gold Mythic+ Keystone & Random Dungeon Finder
// Shared by GameClient and WorldEditor PIE
void DrawWowDungeonFinderWindow(bool* pOpen,
                                WowDungeonFinderState& state,
                                const UnitInspectorView* hero,
                                EntityHandle heroHandle,
                                SimWorld& sim,
                                SceneRenderer& renderer,
                                AudioEngine& audio,
                                float animTimeSec);

} // namespace wce
