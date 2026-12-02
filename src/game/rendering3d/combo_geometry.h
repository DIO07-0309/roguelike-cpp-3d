#pragma once
#include <vector>
#include "types/combat_types.h"
#include "types/weapon_types.h"

// P3-combo: 把真实判定几何 (AttackGeometry) 盖到武器斩击特效上.
// 只作用于 tier 武器 kind (combo_tier >= 0); 非武器特效零影响.
// 尺寸取 geo 原值, 不乘任何表现系数 — 保证特效范围 == 伤害判定范围.
void stamp_weapon_geometry(std::vector<Effect>& effects, const AttackGeometry& geo);
