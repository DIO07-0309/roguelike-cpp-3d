#include "combo_preview.h"
#include "combo_vfx_palette.h"

int g_combo_preview_stage = -1;
bool g_relic_preview = false;

void combo_preview_inject(std::vector<Effect>& effects, float px, float py) {
    if (g_combo_preview_stage < 0 || g_combo_preview_stage > 2) return;
    // 三段平铺, 各用剑的真实判定几何 (sword_common: range=2格, stage0 RECTANGLE
    // 全宽=0.8格, stage1 SECTOR 半角=90°, stage2 CAPSULE 半径=0.8格), 不放大.
    static const int shapes[3] = {2, 1, 3};
    static const float widths[3] = {0.8f * 32.0f, 90.0f, 0.8f * 32.0f};
    static const float offsets[3] = {-95.0f, 0.0f, 95.0f};
    static const char* kinds[3] = {"slash_arc_1", "slash_arc_2", "slash_arc_3"};
    for (int tier = 0; tier < 3; ++tier) {
        Effect fx;
        fx.kind = kinds[tier];
        fx.world_x = px + offsets[tier];
        fx.world_y = py - 55.0f;
        fx.radius = 2.0f * 32.0f;
        fx.color = combo_tint(tier);
        fx.duration = 10.0f;
        fx.elapsed = 2.0f;
        fx.direction = Direction::RIGHT;
        fx.hit_shape = shapes[tier];
        fx.width_px = widths[tier];
        fx.range_px = 2.0f * 32.0f;
        fx.origin = {fx.world_x, fx.world_y};
        effects.push_back(fx);
    }
}
