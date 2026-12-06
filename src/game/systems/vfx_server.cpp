#include "vfx_server.h"
#include "data/vfx_recipe.h"  // G5.8.5
#include "core/service_locator.h"      // Q4.6: 间接访问 Audio/Presentation
#include "core/scene_tree.h"
#include "audio/audio_server.h"
#include "director/presentation_system_director.h"
#include "combat_system.h"             // RNG-002: visual_rng (视觉掷骰独立流)
#include <cmath>
#include <algorithm>
#include <cstring>
#include <unordered_map>

// G40: 装饰特效统一出口 — 按流派 BuildTheme 缩放半径/尺寸。
// 仅纯装饰特效走这里 (explosion/spark/smoke/flash/shockwave);
// ring() 系刻意不走: 它同时服务 Boss 电报与攻击范围环, 缩放了会误导玩家。
static VFXModifier _vfx_theme() {
    auto* pres = ServiceLocator::get<PresentationSystemDirector>();
    return pres ? pres->get_theme().vfx : VFXModifier{};
}

// themed=false 时半径原样返回 (电报/未声明装饰的特效)
static float _themed_radius(const char* kind, float radius, bool themed) {
    if (!themed) return radius;
    VFXModifier m = _vfx_theme();
    // spark 用小尺寸乘数, 其余用爆炸/光晕半径乘数
    return radius * (std::strcmp(kind, "spark") == 0 ? m.spark_scale : m.explosion_scale);
}

static Effect _ef(const char* k, float x, float y, float r, Color c, float d,
                  bool themed = false) {
    Effect e;
    e.kind = k;
    e.world_x = x;
    e.world_y = y;
    e.radius = _themed_radius(k, r, themed);
    e.color = c;
    e.duration = d;
    e.elapsed = 0;
    e.themed = themed;
    return e;
}

// ═══════════════════════════════════════════════════════════════
// G5.8.1 — 9 Composable VFX Primitives
// 注: Effect 生命周期/渲染由 game_scene.active_effects + GameRenderer 管理
// ═══════════════════════════════════════════════════════════════

void VFXServer::ring(float cx, float cy, float radius, Color c, int layers, float dur,
                     float layer_delay) {
    for (int i = 0; i < layers; i++) {
        Effect ef = _ef("ring", cx, cy, radius * (0.5f + i * 0.25f),
                        Color{c.r,c.g,c.b,(unsigned char)(c.a - (unsigned char)(i*40))}, dur);
        ef.start_delay = layer_delay * i;  // G5.8.8: 层间错峰
        effects.push_back(ef);
    }
}

void VFXServer::beam(float sx, float sy, float tx, float ty, Color c, float dur) {
    effects.push_back({"bolt", sx, sy, 0, c, dur, 0, Direction::DOWN, tx, ty, 1});
}

void VFXServer::lightning(float sx, float sy, float tx, float ty, int branches, Color c, float dur) {
    // Main bolt
    effects.push_back({"bolt", sx, sy, 0, c, dur, 0, Direction::DOWN, tx, ty, 1});
    // Jagged offset lines for electricity effect
    for (int j = 0; j < branches; j++) {
        // RNG-002: 视觉掷骰走 visual_rng 独立流, 不吃 gameplay rng
        float off = (float)((int)visual_rng() % 12 - 6);
        Color dim = {c.r, c.g, c.b, (unsigned char)(c.a / 2)};
        effects.push_back({"bolt", sx + off, sy + off, 0, dim, dur * 0.6f, 0, Direction::DOWN, tx + off, ty + off});
    }
}

void VFXServer::explosion(float cx, float cy, float radius, Color c, int count, float dur) {
    // G40: 纯装饰 — 内层火花按 spark_scale 缩放。
    // 外层 ring() 刻意不缩放: 它的半径常被当作"这波炸多大"的判读依据
    ring(cx, cy, radius * 0.6f, c, 2, dur);
    for (int i = 0; i < count; i++) {
        // RNG-002: 视觉掷骰走 visual_rng 独立流, 不吃 gameplay rng
        float a = (float)(visual_rng() % 360) * DEG2RAD;
        float d = radius * (0.3f + (float)(visual_rng() % 70) / 100.0f);
        effects.push_back(_ef("spark", cx + cosf(a) * d, cy + sinf(a) * d,
                              2.0f + (float)(visual_rng() % 4), c, dur * 0.8f, true));
    }
}

void VFXServer::shockwave(float cx, float cy, float radius, Color c, int layers, float dur) {
    // 外层 ring 不缩放 (可能被当作冲击判读), 内层 flash 是纯装饰
    ring(cx, cy, radius, c, layers, dur);
    effects.push_back(_ef("flash", cx, cy, radius * 0.4f,
                          Color{c.r,c.g,c.b,(unsigned char)(c.a / 3)}, dur * 0.5f, true));
}

void VFXServer::slash_arc(float cx, float cy, Direction dir, float radius, Color c, float dur) {
    effects.push_back({"slash_arc", cx, cy, radius, c, dur, 0, dir});
}

void VFXServer::smoke_puff(float cx, float cy, float radius, Color c, int count, float dur) {
    for (int i = 0; i < count; i++)
        // RNG-002: 视觉掷骰走 visual_rng 独立流, 不吃 gameplay rng
        effects.push_back(_ef("smoke", cx + (float)(visual_rng()%24 - 12), cy + (float)(visual_rng()%24 - 12),
                              radius * (0.5f + (float)(visual_rng()%50)/100.0f), c, dur, true));
}

void VFXServer::spark_burst(float cx, float cy, int count, Color c, float dur) {
    for (int i = 0; i < count; i++) {
        // RNG-002: 视觉掷骰走 visual_rng 独立流, 不吃 gameplay rng
        float a = (float)(visual_rng() % 360) * DEG2RAD;
        float d = 5.0f + (float)(visual_rng() % 28);
        effects.push_back(_ef("spark", cx + cosf(a) * d, cy + sinf(a) * d,
                              1.5f + (float)(visual_rng() % 4), c, dur, true));
    }
}

void VFXServer::aura_ring(float cx, float cy, float radius, Color c, float dur) {
    effects.push_back({"shield_ring", cx, cy, radius, c, dur, 0});
    spark_burst(cx, cy, 6, Color{c.r,c.g,c.b,(unsigned char)(c.a / 2)}, dur * 0.7f);
}

void VFXServer::flash(float cx, float cy, float radius, Color c, float dur) {
    effects.push_back(_ef("flash", cx, cy, radius, c, dur, true));
}

// ═══════════════════════════════════════════════════════════════
// G5.8.5: Color preset + Recipe dispatcher
// ═══════════════════════════════════════════════════════════════

Color VFXServer::preset_color(const std::string& name) {
    // skill build colors
    if (name == "ice")        return {100, 200, 255, 200};
    if (name == "fire")       return {255, 120, 30, 200};
    if (name == "lightning")  return {200, 220, 255, 240};
    if (name == "blood")      return {220, 30, 50, 220};
    if (name == "shadow")     return {80, 30, 160, 200};
    if (name == "nature")     return {100, 255, 100, 200};
    if (name == "holy")       return {255, 220, 80, 200};
    if (name == "void")       return {80, 20, 120, 200};
    if (name == "gold")       return {255, 200, 50, 200};
    if (name == "red")        return {255, 80, 80, 200};
    if (name == "white")      return {200, 200, 200, 160};
    // G5.8.8-fix: vfx_recipes.json presets (poison/time/heal/bleed/summon)
    if (name == "poison")     return {100, 200, 50, 220};
    if (name == "time")       return {180, 160, 220, 220};
    if (name == "heal")       return {80, 220, 120, 220};
    if (name == "bleed")      return {200, 40, 40, 220};
    if (name == "summon")     return {180, 140, 220, 220};
    return {200, 200, 200, 200};
}

// G5.8.8: 单步分发 — 由 play_recipe 调用, 支持 JSON 全部 kind
// ── G53: step 公共取色/计数 (多个 emit 分支都要用) ──
static Color step_color(const VFXStep& step) {
    return step.color_preset.empty()
           ? Color{255, 200, 50, 220}
           : VFXServer::preset_color(step.color_preset);
}

static int step_count(const VFXStep& step, int level) {
    return step.count + level / 2; // level scales count
}

// ── G53: VFX 派发表 (原 43 行 if 链) ──
// beam/bolt/lightning 需要算端点, 各自带 target 解析; 其余直接调 vfx API。
using VFXEmit = void (*)(VFXServer&, const VFXStep&, float, float,
                         Direction, float, float, int);

// beam/bolt 共用: 显式目标 (tx/ty) 优先, 否则按 direction+dist 算端点;
// 零长跳过 (G10.5-B B5)
static void _vfx_emit_beam_like(VFXServer& vfx, const VFXStep& step,
                                float cx, float cy, float tx, float ty) {
    float btx = tx ? tx : cx + cosf(step.direction_rad) * step.target_dist;
    float bty = ty ? ty : cy + sinf(step.direction_rad) * step.target_dist;
    float blen = hypotf(btx - cx, bty - cy);
    // G10.5-B B5: 零长 beam/bolt 跳过 (tx=0 且 target_dist=0 时退化为不可见点)
    if (blen > 1.0f) vfx.beam(cx, cy, btx, bty, step_color(step), step.duration);
}

static void _emit_ring(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                       Direction, float, float, int level) {
    vfx.ring(cx, cy, st.radius, step_color(st), st.layers + level / 2,
             st.duration, st.layer_delay);
}

static void _emit_beam(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                      Direction, float tx, float ty, int) {
    _vfx_emit_beam_like(vfx, st, cx, cy, tx, ty);
}

static void _emit_lightning(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                            Direction, float tx, float ty, int level) {
    float ltx = tx ? tx : cx + cosf(st.direction_rad) * st.target_dist;
    float lty = ty ? ty : cy + sinf(st.direction_rad) * st.target_dist;
    float llen = hypotf(ltx - cx, lty - cy);
    if (llen > 1.0f)
        vfx.lightning(cx, cy, ltx, lty, step_count(st, level), step_color(st),
                      st.duration);
}

static void _emit_explosion(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                            Direction, float, float, int level) {
    vfx.explosion(cx, cy, st.radius, step_color(st), step_count(st, level),
                  st.duration);
}

static void _emit_shockwave(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                            Direction, float, float, int level) {
    vfx.shockwave(cx, cy, st.radius, step_color(st), step_count(st, level),
                  st.duration);
}

static void _emit_slash_arc(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                            Direction dir, float, float, int) {
    vfx.slash_arc(cx, cy, dir, st.radius, step_color(st), st.duration);
}

// G5.8.8-fix: cone 独立 kind, 使用 GameRenderer 的矩形锥形渲染
static void _emit_cone(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                       Direction dir, float, float, int) {
    Effect ef = {"cone", cx, cy, st.radius, step_color(st), st.duration, 0, dir};
    vfx.effects.push_back(ef);
}

static void _emit_smoke_puff(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                             Direction, float, float, int level) {
    vfx.smoke_puff(cx, cy, st.radius, step_color(st), step_count(st, level),
                   st.duration);
}

static void _emit_spark_burst(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                              Direction, float, float, int level) {
    vfx.spark_burst(cx, cy, step_count(st, level), step_color(st), st.duration);
}

static void _emit_aura_ring(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                            Direction, float, float, int) {
    vfx.aura_ring(cx, cy, st.radius, step_color(st), st.duration);
}

static void _emit_flash(VFXServer& vfx, const VFXStep& st, float cx, float cy,
                        Direction, float, float, int) {
    vfx.flash(cx, cy, st.radius, step_color(st), st.duration);
}

// kind 字符串 -> emit 函数 (未知 type 静默忽略, 与原 if 链末行行为一致)
static const std::unordered_map<std::string, VFXEmit>& _vfx_emit_table() {
    static const std::unordered_map<std::string, VFXEmit> tbl = {
        {"ring",      _emit_ring},
        {"beam",      _emit_beam},
        {"bolt",      _emit_beam},
        {"lightning", _emit_lightning},
        {"explosion", _emit_explosion},
        {"shockwave", _emit_shockwave},
        {"slash_arc", _emit_slash_arc},
        {"cone",      _emit_cone},
        {"smoke",     _emit_smoke_puff},
        {"spark",     _emit_spark_burst},
        {"aura",      _emit_aura_ring},
        {"flash",     _emit_flash},
    };
    return tbl;
}

static void _emit_step(VFXServer& vfx, const VFXStep& step, float cx, float cy,
                       Direction dir, float tx, float ty, int level) {
    const auto& tbl = _vfx_emit_table();
    auto it = tbl.find(step.type);
    if (it != tbl.end())
        it->second(vfx, step, cx, cy, dir, tx, ty, level);
}

void VFXServer::play_recipe(const char* recipe_id, float cx, float cy,
                             Direction dir, float tx, float ty, int level) {
    const VFXRecipe* recipe = get_vfx_recipe(recipe_id);
    // G9.3: if direct lookup fails, try "skill_" prefix for skill recipes
    if (!recipe) {
        std::string prefixed = "skill_" + std::string(recipe_id);
        recipe = get_vfx_recipe(prefixed.c_str());
    }
    if (!recipe) {
        // fallback: generic slash + spark
        slash_arc(cx, cy, dir, 56.0f, {255, 80, 80, 200});
        spark_burst(cx, cy, 6, {255, 120, 80, 255}, 0.30f);
        return;
    }

    // Q4.6: 消费 recipe 的 sfx / camera_shake 字段
    if (!recipe->sfx.empty()) {
        auto* tree = ServiceLocator::get<SceneTree>();
        if (tree) tree->get_audio()->play_sfx(recipe->sfx.c_str(), 0.6f);
    }
    if (recipe->camera_shake > 0) {
        auto* pres = ServiceLocator::get<PresentationSystemDirector>();
        if (pres) pres->trigger_shake(recipe->camera_shake * 0.8f);
    }

    for (auto& step : recipe->steps) {
        size_t start_idx = effects.size();
        _emit_step(*this, step, cx, cy, dir, tx, ty, level);
        // G5.8.8: 分镜延迟 — 该步新生成的特效统一挂 start_delay
        if (step.delay > 0)
            for (size_t i = start_idx; i < effects.size(); i++)
                effects[i].start_delay = step.delay;
    }
}

// P1: 武器配方 — 把几何步半径钳到真实判定范围; 粒子/弹道步保留.
// 不调用 play_recipe: 它会重复播 recipe 的 sfx/shake, 且几何半径是固定值.
void VFXServer::play_recipe_scaled(const char* recipe_id, float cx, float cy,
                                   Direction dir, float range_px) {
    if (!recipe_id || !*recipe_id || range_px <= 0.0f) return;
    const VFXRecipe* recipe = get_vfx_recipe(recipe_id);
    if (!recipe) {
        const std::string prefixed = "skill_" + std::string(recipe_id);
        recipe = get_vfx_recipe(prefixed.c_str());
    }
    if (!recipe) return;  // 不 fallback 固定几何 (会超判定范围)
    for (const auto& step : recipe->steps) {
        const std::size_t start = effects.size();
        _emit_step(*this, step, cx, cy, dir, 0.0f, 0.0f, 1);
        const bool is_geometry = (step.type == "ring" || step.type == "slash_arc" ||
            step.type == "cone" || step.type == "shockwave" ||
            step.type == "explosion" || step.type == "aura");
        for (std::size_t i = start; i < effects.size(); ++i) {
            Effect& e = effects[i];
            if (step.delay > 0) e.start_delay = step.delay;
            if (is_geometry && e.radius > range_px) e.radius = range_px;
        }
    }
}

// ═══════════════════════════════════════════════════════════════
// Backward-compat wrappers — all rewritten as primitive compositions
// ═══════════════════════════════════════════════════════════════

void VFXServer::player_attack(float cx, float cy, float range, const AttackEvolutionState& evo) {
    Color c = (evo.level == 1) ? Color{255,200,50,200}
            : (evo.level == 2) ? Color{255,150,40,220} : Color{255,200,40,240};
    int n = (evo.level == 1) ? 4 : (evo.level == 2) ? 6 : 10;
    ring(cx, cy, range * (0.6f + evo.level * 0.3f), c, 1, 0.20f + evo.level * 0.05f);
    spark_burst(cx, cy, n, {255,220,100,255}, 0.25f);
    if (evo.level >= 3) flash(cx, cy, range * 0.8f, {255,220,60,100}, 0.20f);
}

void VFXServer::heal(float cx, float cy, int) {
    ring(cx, cy, 40, {100,255,100,180}, 1, 0.5f);
    spark_burst(cx, cy, 6, {150,255,150,255}, 0.4f);
}

void VFXServer::monster_attack(float mx, float my, float px, float py, Color c) {
    beam(mx, my, px, py, c, 0.25f);
}

void VFXServer::boss_cone(float cx, float cy)   { ring(cx, cy, 96, {200,40,40,200}, 1, 0.5f); }
void VFXServer::boss_circle(float cx, float cy)  { ring(cx, cy, 80, {220,50,50,200}, 1, 0.5f); }
void VFXServer::boss_summon(float cx, float cy)  { ring(cx, cy, 64, {150,50,200,200}, 1, 0.5f); }
void VFXServer::time_stop(float cx, float cy)    { ring(cx, cy, 200, {180,180,200,150}, 1, 0.8f); }
void VFXServer::hit_flash(float x, float y, float s) { flash(x, y, s*0.8f, {255,255,255,200}, 0.15f); }

// ── G5.8 Boss Phase2 VFX ──

void VFXServer::boss_phase2_flash(float cx, float cy, Color tint) {
    flash(cx, cy, 300.0f, {tint.r,tint.g,tint.b,180}, 0.60f);
    shockwave(cx, cy, 100.0f, {tint.r,tint.g,tint.b,200}, 4, 0.55f);
    explosion(cx, cy, 80.0f, {tint.r,tint.g,tint.b,240}, 20, 0.50f);
}

void VFXServer::portal_entry(float cx, float cy) {
    aura_ring(cx, cy, 18.0f, {80, 180, 255, 200}, 1.2f);
    spark_burst(cx, cy, 6, {120, 200, 255, 180}, 0.4f);
}

// ═══════════════════════════════════════════════════════════
// A9: 武器特效增强 (15 种新特效)
// ═══════════════════════════════════════════════════════════

void VFXServer::slash_arc_1(float cx, float cy, Direction dir, float radius, Color c, float dur) {
    effects.push_back({"slash_arc_1", cx, cy, radius, c, dur, 0, dir});
}

void VFXServer::slash_arc_2(float cx, float cy, Direction dir, float radius, Color c, float dur) {
    effects.push_back({"slash_arc_2", cx, cy, radius, c, dur, 0, dir});
}

void VFXServer::pierce_beam_1(float sx, float sy, float tx, float ty, Color c, float dur) {
    effects.push_back({"pierce_beam_1", sx, sy, 0, c, dur, 0, Direction::DOWN, tx, ty, 1});
}

void VFXServer::pierce_beam_2(float sx, float sy, float tx, float ty, Color c, float dur) {
    effects.push_back({"pierce_beam_2", sx, sy, 0, c, dur, 0, Direction::DOWN, tx, ty, 1});
}

void VFXServer::pierce_beam_3(float sx, float sy, float tx, float ty, Color c, float dur) {
    effects.push_back({"pierce_beam_3", sx, sy, 0, c, dur, 0, Direction::DOWN, tx, ty, 1});
}

void VFXServer::whip_arc_1(float cx, float cy, Direction dir, float radius, Color c, float dur) {
    effects.push_back({"whip_arc_1", cx, cy, radius, c, dur, 0, dir});
}

void VFXServer::whip_arc_2(float cx, float cy, Direction dir, float radius, Color c, float dur) {
    effects.push_back({"whip_arc_2", cx, cy, radius, c, dur, 0, dir});
}

void VFXServer::whip_arc_3(float cx, float cy, Direction dir, float radius, Color c, float dur) {
    effects.push_back({"whip_arc_3", cx, cy, radius, c, dur, 0, dir});
}

void VFXServer::bolt_spread_1(float cx, float cy, float tx, float ty, Color c, float dur) {
    effects.push_back({"bolt_spread_1", cx, cy, 0, c, dur, 0, Direction::DOWN, tx, ty, 1});
}

void VFXServer::bolt_spread_2(float cx, float cy, float tx, float ty, Color c, float dur) {
    effects.push_back({"bolt_spread_2", cx, cy, 0, c, dur, 0, Direction::DOWN, tx, ty, 1});
}

void VFXServer::smash_impact_1(float cx, float cy, float radius, Color c, float dur) {
    effects.push_back({"smash_impact_1", cx, cy, radius, c, dur, 0});
}

void VFXServer::smash_impact_3(float cx, float cy, float radius, Color c, float dur) {
    effects.push_back({"smash_impact_3", cx, cy, radius, c, dur, 0});
}
