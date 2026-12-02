#include "combo_geometry.h"
#include "combo_vfx_palette.h"

void stamp_weapon_geometry(std::vector<Effect>& effects, const AttackGeometry& geo) {
    // 圆形/投射物没有差异化形状, 不 stamp (保留原特效路径).
    if (geo.shape != HitShape::SECTOR && geo.shape != HitShape::RECTANGLE &&
        geo.shape != HitShape::CAPSULE) return;
    for (Effect& effect : effects) {
        if (combo_tier(effect.kind.c_str()) < 0) continue;
        // 只 stamp 代表攻击弧形状的 kind; 其他打击特效仍走原路径, 避免形状叠加混乱.
        if (effect.kind.rfind("slash_arc_", 0) != 0 &&
            effect.kind != "smash_impact_3") continue;
        effect.hit_shape = (int)geo.shape;
        effect.width_px = geo.width_px;
        effect.range_px = geo.range_px;
        effect.origin = geo.origin;
    }
}
