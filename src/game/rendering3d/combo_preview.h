#pragma once
#include <vector>
#include "types/combat_types.h"  // Effect

// P3-combo 取证 hook (仅 --combo-preview N 时启用, 正常游戏恒关).
// 在玩家前方平铺注入三段武器斩击特效 (各用 tier 色), 冻结 elapsed 供 autoshot 对照截图.
extern int g_combo_preview_stage;  // -1=关闭; 0/1/2=强制段位
extern bool g_relic_preview;       // P2b5: 强制高光圣物特写 (仅 --relic-preview)

void combo_preview_inject(std::vector<Effect>& effects, float px, float py);
