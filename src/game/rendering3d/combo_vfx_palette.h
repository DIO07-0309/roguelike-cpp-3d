#pragma once
#include "raylib.h"

// P3-combo: 三段连击特效的配色与段位解析 (纯函数, 便于闸门测试).
// 武器攻击 kind 白名单 → 连击段位 (0轻/1强/2重; 非武器 -1).
int combo_tier(const char* kind);

// 三段高对比配色: 轻=冷银白 / 强=亮金 / 重=橙红 (两两色差 >60).
// 只改颜色 — 特效尺寸/位置严格由 player_controller 的真实判定几何决定, 此处不碰.
Color combo_tint(int tier);

// Direction 枚举 → x/z 平面朝向角 (弧度): RIGHT=0 DOWN=π/2 LEFT=π UP=-π/2.
float combo_direction_angle(int direction);
