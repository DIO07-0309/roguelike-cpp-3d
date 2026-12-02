#include "combo_vfx_palette.h"
#include <cstring>
#include <cmath>

float combo_direction_angle(int direction) {
    // Direction: DOWN=0 UP=1 LEFT=2 RIGHT=3 (entity.h), 与 _forward_vec 同源.
    const float kPi = std::acos(-1.0f);
    if (direction == 1) return -kPi / 2.0f;  // UP
    if (direction == 0) return kPi / 2.0f;   // DOWN
    if (direction == 2) return kPi;          // LEFT
    return 0.0f;                              // RIGHT (default)
}

int combo_tier(const char* kind) {
    static const char* families[] = {"slash_arc_", "smash_impact_", "whip_arc_",
                                      "pierce_beam_", "bolt_spread_"};
    bool weapon = false;
    for (const char* f : families)
        if (std::strncmp(kind, f, std::strlen(f)) == 0) { weapon = true; break; }
    if (!weapon) return -1;
    const char* tail = std::strrchr(kind, '_');
    if (!tail || tail[1] == '\0') return -1;
    int tier = tail[1] - '1';  // '_1'→0 '_2'→1 '_3'→2
    return (tier >= 0 && tier <= 2) ? tier : -1;
}

Color combo_tint(int tier) {
    if (tier == 0) return Color{190, 225, 255, 255};  // 冷银白
    if (tier == 1) return Color{255, 210, 60, 255};   // 亮金
    return Color{255, 90, 40, 255};                    // 橙红
}
