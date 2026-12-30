#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

namespace wce {

// Shared lightweight UI state for the v37 progression windows
// (reputation / mount collection / glyph & rune).
struct WowProgressionWindowState {
    int glyphRuneTab = 0;        // 0: 雕文, 1: 符文
    int selectedEquipSlot = -1;  // rune tab: equipment slot being socketed
    int32_t player = 1;
};

// [U] 声望窗口：按阵营分组显示声望值 / 阶层 / 进度 / 商店折扣
void DrawWowReputationWindow(bool* pOpen,
                             WowProgressionWindowState& state,
                             SimWorld& sim,
                             SceneRenderer& renderer,
                             AudioEngine& audio,
                             float animTimeSec);

// [Y] 坐骑收藏窗口：展示已解锁/未解锁坐骑与解锁条件，可召唤/收起坐骑
void DrawWowMountCollectionWindow(bool* pOpen,
                                  WowProgressionWindowState& state,
                                  EntityHandle heroHandle,
                                  SimWorld& sim,
                                  SceneRenderer& renderer,
                                  AudioEngine& audio,
                                  float animTimeSec);

// [O] 雕文与符文窗口：6 个雕文槽(3 主 + 3 次)铭刻/取下 + 装备槽符文镶嵌/取下
void DrawWowGlyphRuneWindow(bool* pOpen,
                            WowProgressionWindowState& state,
                            EntityHandle heroHandle,
                            SimWorld& sim,
                            SceneRenderer& renderer,
                            AudioEngine& audio,
                            float animTimeSec);

} // namespace wce