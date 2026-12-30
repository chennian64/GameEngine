#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

namespace wce {

struct WowEnchanterWindowState {
    int activeTab = 0;         // 0: 装备分解, 1: 装备附魔, 2: 宝石镶嵌, 3: 词缀洗练
    int activeNpcIdx = 0;      // 当前选中的附魔商人索引
    bool activeNpcChosen = false; // 首次打开自动选离英雄最近的附魔商人
    int selectedEquipSlot = 0; // 附魔 / 宝石镶嵌页选中的装备槽位
    int selectedReforgeSlot = 0; // 词缀洗练页选中的装备槽位
    int batchMaxRarity = 1;    // 批量分解最高品质 (0:普通白, 1:优秀绿, 2:稀有蓝)
};

// 魔兽风格 [Shift+E] 附魔商人窗口：
// 1) 装备分解：将背包装备分解为附魔材料与宝石材料（支持单件预览与按品质批量分解）
// 2) 装备附魔：消耗对应附魔材料与金币，为已穿戴装备施加附魔
// 3) 宝石镶嵌：优先消耗背包现成宝石，否则消耗宝石材料与金币为装备孔镶嵌宝石
// 4) 词缀洗练：消耗材料与金币重新 roll 装备的随机词缀（套装固定底子不动，只重 roll 额外随机部分）
void DrawWowEnchanterWindow(bool* pOpen,
                            WowEnchanterWindowState& state,
                            const UnitInspectorView* hero,
                            EntityHandle heroHandle,
                            SimWorld& sim,
                            SceneRenderer& renderer,
                            AudioEngine& audio,
                            float animTimeSec);

} // namespace wce
