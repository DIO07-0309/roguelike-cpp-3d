#include "combo_preview.h"
#include "combo_vfx_palette.h"

int g_combo_preview_stage = -1;

void combo_preview_inject(std::vector<Effect>& effects, float px, float py) {
    if (g_combo_preview_stage < 0 || g_combo_preview_stage > 2) return;
    // 三段全部注入, 在玩家周围平铺, 各用 tier 色 + 同一圆环几何 —
    // 用于对照图验证颜色分层 (不做形态差异化; 尺寸固定, 不放大).
    static const float offsets[3] = {-110.0f, 0.0f, 110.0f};
    for (int tier = 0; tier < 3; ++tier) {
        Effect fx;
        static const char* kinds[3] = {"slash_arc_1", "slash_arc_2", "slash_arc_3"};
        fx.kind = kinds[tier];
        fx.world_x = px + offsets[tier];
        fx.world_y = py - 70.0f;
        fx.radius = 64.0f;
        fx.color = combo_tint(tier);
        fx.duration = 10.0f;
        fx.elapsed = 2.0f;
        fx.direction = Direction::RIGHT;
        effects.push_back(fx);
    }
}
