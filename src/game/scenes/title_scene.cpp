#include "title_scene.h"
#include "floor_select_scene.h"
#include "tutorial_scene.h"
#include "game_scene.h"
#include "slot_select_scene.h"   // G10.9-C: 三档选择
#include "meta_tree_scene.h"     // P2-meta: 局外成长永久入口
#include "scene_tree.h"
#include "audio/audio_server.h"
#include "config.h"
#include "save/save_manager.h"
#include "core/logger.h"
#include "resources/resource_manager.h"     // G10.7-B2: 舞台层素材
#include "game/rendering/sprite_renderer.h"  // G10.7-B2: draw_sprite
#include <cmath>

extern Font g_font, g_font_small;
extern bool g_font_loaded;

// Q4.5: 键盘/鼠标共用动作分发 — 单一职责
bool TitleScene::_activate(const std::string& action) {
    auto* tree = get_tree();
    if (!tree) return false;
    tree->get_audio()->play_sfx("ui_confirm", 0.5f);

    // G10.9-C2/C3/C4: 三个入口统一走选档界面, 差异只在 Mode → 抽 _open_slot_select
    if (action == "new")
        return _open_slot_select(SlotSelectScene::Mode::NEW_GAME, "新游戏 → 选档");
    if (action == "continue" && has_save)
        return _open_slot_select(SlotSelectScene::Mode::CONTINUE_GAME, "继续游戏 → 选档");
    if (action == "select")
        return _open_slot_select(SlotSelectScene::Mode::SELECT_FLOOR, "选关 → 选档");
    if (action == "meta") {
        auto ms = std::make_shared<MetaTreeScene>();
        ms->name = "MetaTreeScene";
        tree->change_scene(ms);
        LOG_INFO("标题 → 局外天赋树");
        return true;
    }
    if (action == "tutorial") {
        auto ts = std::make_shared<TutorialScene>();
        ts->name = "TutorialScene";
        tree->change_scene(ts);
        LOG_INFO("进入教程");
        return true;
    }
    if (action == "fullscreen") {
        // G10.7-B4: 修复鼠标点击"全屏切换"无反应 — _activate 缺此分支,
        // 只有全局 G 键响应 (审计发现的 bug #2)
        ToggleFullscreen();
        return true;
    }
    if (action == "quit") {
        tree->quit();
        return true;
    }
    return false;
}

// G11.1: G10.9 三个入口 (新游戏/继续/选关) 结构完全一致, 仅 Mode 与日志文案不同
bool TitleScene::_open_slot_select(SlotSelectScene::Mode mode, const char* log_msg) {
    auto* tree = get_tree();
    if (!tree) return false;
    auto sss = std::make_shared<SlotSelectScene>();
    sss->name = "SlotSelectScene";
    sss->mode = mode;
    tree->change_scene(sss);
    LOG_INFO("%s", log_msg);
    return true;
}

void TitleScene::_enter_tree() {
    // 每次进入标题画面时重新检测存档状态
    // G10.9-B2: 任一槽有档即算 (选关用各槽自身 maxf; 此处 max_floor = 全槽最大)
    has_save = false;
    max_floor = 1;
    for (auto& s : SaveManager::get_all_slots()) {
        if (s.exists) {
            has_save = true;
            if (s.max_floor > max_floor) max_floor = s.max_floor;
        }
    }
    LOG_INFO("标题画面: has_save=%d max_floor=%d", has_save, max_floor);
}

void TitleScene::_ready() {
    name = "TitleScene";
    items = {
        {"N", "新游戏", "new", {255, 200, 50, 255}},
        {"C", "继续游戏", "continue", {100, 200, 100, 255}},
        {"F", "选关", "select", {100, 180, 255, 255}},
        {"M", "局外成长", "meta", {200, 170, 255, 255}},
        {"T", "新手教程", "tutorial", {200, 180, 120, 255}},
        {"G", "全屏切换", "fullscreen", {160, 160, 200, 255}},
        {"Esc", "退出", "quit", {200, 100, 100, 255}},
    };
}

void TitleScene::_process(double delta) {
    anim_time += (float)delta;
}

// ══════════════════════════════════════════════════════════════
// G10.7-B2: 电影海报舞台层 — 先建舞台, 角色层 B3 再上
// 纵深渐变 → 透视地板 → 两侧石墙 → 尽头拱门 → 火光余烬 → 径向 vignette
// 全部使用游戏内素材与色板 (wall/floor/door 纹理 + kenney 色系)
// ══════════════════════════════════════════════════════════════
// G13: 懒加载舞台素材 (一次)
void TitleScene::_load_stage_tex() {
    if (_stage_tex.loaded) return;
    auto& rm = ResourceManager::inst();
    SpriteDef d;
    _stage_tex.wall  = rm.sprite_by_key("wall", d);
    _stage_tex.floor = rm.sprite_by_key("floor", d);
    _stage_tex.door  = rm.sprite_by_key("door", d);
    _stage_tex.loaded = true;
}

// G13: 层1 — 纵深渐变 (顶黑 → 中部地牢暖暗, bell 曲线)
void TitleScene::_draw_stage_gradient(int sw, int sh) {
    const int GRAD_STEPS = 12;
    for (int i = 0; i < GRAD_STEPS; i++) {
        const float t = (float)i / (GRAD_STEPS - 1);          // 0=顶 1=底
        const float k = 0.35f + 0.65f * sinf(t * 3.14159f);   // 中部最亮
        const Color c = {
            (unsigned char)(14 + 24 * k),
            (unsigned char)(10 + 18 * k),
            (unsigned char)(22 + 32 * k), 255 };
        DrawRectangle(0, (int)(sh * t) - sh / GRAD_STEPS / 2,
                      sw, sh / GRAD_STEPS + 2, c);
    }
}

// G13: 层2 — 透视地板 (行高逐行压缩, 近大远小)
void TitleScene::_draw_stage_floor(int sw, int sh) {
    if (_stage_tex.floor.id <= 0) return;
    SpriteDef fd; fd.frame_w = 32; fd.frame_h = 32;
    float y = sh * 0.52f;                    // 地平线
    const int rows = 9;
    for (int r = 0; r < rows; r++) {
        const float depth = (float)r / (rows - 1);          // 0=远 1=近
        const float row_h = 22 + 46 * depth * depth;        // 行高: 远 22px → 近 68px
        const float dim = 0.30f + 0.70f * depth;            // 远暗近亮
        const int cols = (int)(sw / 44) + 2;
        for (int c = 0; c < cols; c++) {
            const float x = c * 44.0f - (r % 2) * 22.0f;    // 交错砖缝
            SpriteRenderer::draw_sprite(_stage_tex.floor, fd, 0,
                {x, y, 46.0f, row_h},
                Color{255, 255, 255, (unsigned char)(dim * 235)});
        }
        y += row_h;
        if (y > sh) break;
    }
}

// G13: 层3 — 两侧石墙 (竖排贴墙, 越靠外越暗)
void TitleScene::_draw_stage_walls(int sw, int sh) {
    if (_stage_tex.wall.id <= 0) return;
    SpriteDef wd; wd.frame_w = 32; wd.frame_h = 32;
    const int wall_cols = 3;                          // 每侧 3 列渐隐
    for (int side = 0; side < 2; side++)
        for (int col = 0; col < wall_cols; col++) {
            const float dim = 0.85f - col * 0.28f;    // 0.85 → 0.29
            const float col_w = 54 + col * 10;
            const float x = (side == 0) ? col * col_w : sw - (col + 1) * col_w;
            for (int ry = 0; ry < sh; ry += 44)
                SpriteRenderer::draw_sprite(_stage_tex.wall, wd, 0,
                    {x, (float)ry, col_w, 46.0f},
                    Color{255, 255, 255, (unsigned char)(dim * 240)});
        }
}

// G13: 层4 — 尽头拱门 (门洞深黑 + 门框 + 门内微红光)
void TitleScene::_draw_stage_door(int sw, int sh) {
    if (_stage_tex.door.id <= 0) return;
    SpriteDef dd; dd.frame_w = 32; dd.frame_h = 32;
    const float door_w = 96, door_h = 120;
    const float dx = sw / 2.0f - door_w / 2, dy = sh * 0.52f - door_h;
    DrawRectangle((int)dx + 8, (int)dy + 10, (int)door_w - 16, (int)door_h - 10,
                  Color{8, 6, 12, 255});
    SpriteRenderer::draw_sprite(_stage_tex.door, dd, 0, {dx, dy, door_w, door_h},
                               Color{210, 210, 210, 255});
    const float glow = 0.5f + 0.5f * sinf(anim_time * 1.2f);
    DrawRectangle((int)dx + 14, (int)dy + 18, (int)door_w - 28, (int)door_h - 26,
                  Color{60, 16, 14, (unsigned char)(60 + 30 * glow)});
}

// G13: 层5 — 火光余烬 (拱门两侧光晕 + 上升暖色微粒)
void TitleScene::_draw_stage_embers(int sw, int sh) {
    const float glow = 0.6f + 0.4f * sinf(anim_time * 2.3f);
    const float door_w = 96;
    const float tx[2] = {sw / 2.0f - door_w / 2 - 26, sw / 2.0f + door_w / 2 + 26};
    for (int t = 0; t < 2; t++) {
        const Vector2 c = {tx[t], sh * 0.52f - 34};
        for (int ring = 3; ring >= 1; ring--) {
            const float rad = 10 + ring * 14;
            DrawCircleV(c, rad, Color{255, 120, 40, (unsigned char)(26 * glow / ring)});
        }
        DrawCircleV(c, 4.5f, Color{255, 200, 90, (unsigned char)(150 + 60 * glow)});
    }
    // 上升余烬粒子 (12 颗, 确定性伪随机)
    for (int i = 0; i < 12; i++) {
        const float px = fmodf((float)(i * 97 + 13) * 1.7f + anim_time * 6.0f, (float)sw);
        const float py = sh * 0.55f - fmodf(anim_time * 26.0f + i * 53.0f, sh * 0.4f);
        DrawCircle(px, py, 1.2f + (i % 3) * 0.5f,
                   Color{255, 150, 60, (unsigned char)(70 + 40 * glow)});
    }
}

// G13: 层6 — 径向 vignette (四边向中心暗化)
void TitleScene::_draw_stage_vignette(int sw, int sh) {
    const int V_STEPS = 7;
    for (int i = 0; i < V_STEPS; i++) {
        const float k = 1.0f - (float)i / V_STEPS;          // 越外越暗
        const unsigned char a = (unsigned char)(120 * k * k);
        const int band_v = sh / 14;
        DrawRectangle(0, i * band_v, sw, band_v + 1, Color{6, 5, 10, a});
        DrawRectangle(0, sh - (i + 1) * band_v, sw, band_v + 1, Color{6, 5, 10, a});
    }
    for (int i = 0; i < V_STEPS; i++) {
        const float k = 1.0f - (float)i / V_STEPS;
        const unsigned char a = (unsigned char)(120 * k * k);
        const int band_h = sw / 12;
        DrawRectangle(i * band_h, 0, band_h + 1, sh, Color{6, 5, 10, a});
        DrawRectangle(sw - (i + 1) * band_h, 0, band_h + 1, sh, Color{6, 5, 10, a});
    }
}

void TitleScene::_draw_stage() {
    auto* tree = get_tree();
    if (!tree) return;
    const int sw = tree->get_width(), sh = tree->get_height();

    _load_stage_tex();
    _draw_stage_gradient(sw, sh);   // 层1: 纵深渐变
    _draw_stage_floor(sw, sh);      // 层2: 透视地板
    _draw_stage_walls(sw, sh);      // 层3: 两侧石墙
    _draw_stage_door(sw, sh);       // 层4: 尽头拱门
    _draw_stage_embers(sw, sh);     // 层5: 火光余烬
    _draw_stage_vignette(sw, sh);   // 层6: 径向 vignette
}

// ══════════════════════════════════════════════════════════════
// G10.7-B3: 对峙角色层 — 左玩家阵营 / 右敌方阵营, 近大远小
// 中央留白给标题与菜单 (可读性优先); 全部现有 16×16 素材放大
// ══════════════════════════════════════════════════════════════
// G13: 单角色绘制 — 阴影 + 精灵 (16×16 → size px) + 轻微呼吸浮动
static void _draw_char_sprite(Texture2D tex, float cx, float base_y, float size,
                              float dim, float bob_phase, float anim_time) {
    if (tex.id <= 0) return;
    const float bob = sinf(anim_time * 1.4f + bob_phase) * size * 0.012f;
    const float x = cx - size / 2, y = base_y - size + bob;
    DrawEllipse(cx, base_y + 4, size * 0.32f, size * 0.09f,
                Color{0, 0, 0, (unsigned char)(70 * dim)});
    SpriteDef sd; sd.frame_w = 16; sd.frame_h = 16;
    const unsigned char a = (unsigned char)(255 * dim);
    SpriteRenderer::draw_sprite(tex, sd, 0, {x, y, size, size},
                               Color{255, 255, 255, a});
}

// G13: 底部战利品单件 (武器/装备)
static void _draw_loot_item(Texture2D tex, float cx, float cy, float size) {
    if (tex.id <= 0) return;
    SpriteDef sd; sd.frame_w = 16; sd.frame_h = 16;
    SpriteRenderer::draw_sprite(tex, sd, 0,
        {cx - size / 2, cy - size / 2, size, size},
        Color{255, 255, 255, 200});
}

// G13: 懒加载角色/武器/装备素材 (一次)
void TitleScene::_load_char_tex() {
    if (_char_tex.loaded) return;
    auto& rm = ResourceManager::inst();
    SpriteDef d;
    _char_tex.p_fire  = rm.sprite_by_key("player_fire", d);
    _char_tex.p_ice   = rm.sprite_by_key("player_ice", d);
    _char_tex.p_poison = rm.sprite_by_key("player_poison", d);
    _char_tex.blacksmith = rm.sprite_by_key("npc_blacksmith", d);
    _char_tex.boss_f10 = rm.sprite_by_key("boss_f10", d);
    _char_tex.boss_f5  = rm.sprite_by_key("boss_f5", d);
    _char_tex.shaman  = rm.sprite_by_key("mon_shaman", d);
    _char_tex.skeleton = rm.sprite_by_key("mon_skeleton", d);
    _char_tex.orc     = rm.sprite_by_key("mon_orc", d);
    _char_tex.slime   = rm.sprite_by_key("mon_slime", d);
    _char_tex.tank    = rm.sprite_by_key("mon_tank", d);
    _char_tex.summoner = rm.sprite_by_key("mon_summoner", d);
    _char_tex.bomber  = rm.sprite_by_key("mon_bomber", d);
    _char_tex.charger = rm.sprite_by_key("mon_charger", d);
    _char_tex.w_sword = rm.sprite_by_key("weapon_sword", d);
    _char_tex.w_spear = rm.sprite_by_key("weapon_spear", d);
    _char_tex.w_crossbow = rm.sprite_by_key("weapon_crossbow", d);
    _char_tex.w_dagger = rm.sprite_by_key("weapon_dagger", d);
    _char_tex.armor   = rm.sprite_by_key("item_armor_iron", d);
    _char_tex.potion_red = rm.sprite_by_key("item_potion_red", d);
    _char_tex.potion_blue = rm.sprite_by_key("item_potion_blue", d);
    _char_tex.charm   = rm.sprite_by_key("item_charm", d);
    _char_tex.loaded = true;
}

// G13: 左右纵深队列 + 顶部两角剪影带 (近大远小, 中央留白给标题/菜单)
void TitleScene::_draw_character_flanks(float floor_y) {
    // 左侧纵深队列 (老师反馈修: 拉开间距消除互相遮盖, 纵深阶梯)
    _draw_char_sprite(_char_tex.p_fire, 70, floor_y + 30, 128, 1.0f, 0.0f, anim_time);   // 前景领队
    _draw_char_sprite(_char_tex.p_poison, 190, floor_y - 14, 72, 0.72f, 0.7f, anim_time);// 中景
    _draw_char_sprite(_char_tex.p_ice, 122, floor_y - 118, 56, 0.50f, 1.3f, anim_time);  // 中远更高
    _draw_char_sprite(_char_tex.orc, 248, floor_y - 96, 52, 0.38f, 1.8f, anim_time);     // 远景
    _draw_char_sprite(_char_tex.blacksmith, 55, floor_y - 168, 40, 0.30f, 2.4f, anim_time);

    // 右侧纵深队列 (镜像布局, 同样间距)
    _draw_char_sprite(_char_tex.boss_f10, 890, floor_y + 30, 128, 1.0f, 0.0f, anim_time);
    _draw_char_sprite(_char_tex.shaman, 770, floor_y - 14, 72, 0.72f, 2.6f, anim_time);
    _draw_char_sprite(_char_tex.skeleton, 838, floor_y - 118, 56, 0.50f, 1.9f, anim_time);
    _draw_char_sprite(_char_tex.tank, 712, floor_y - 96, 52, 0.38f, 2.2f, anim_time);
    _draw_char_sprite(_char_tex.slime, 905, floor_y - 168, 40, 0.30f, 3.1f, anim_time);

    // 顶部两角: 中怪剪影带 (移至标题带之下的无字区, 更靠外避标题)
    _draw_char_sprite(_char_tex.summoner, 160, 252, 52, 0.30f, 3.6f, anim_time);
    _draw_char_sprite(_char_tex.charger, 800, 252, 52, 0.30f, 4.1f, anim_time);
    _draw_char_sprite(_char_tex.bomber, 122, 218, 40, 0.25f, 4.6f, anim_time);
    _draw_char_sprite(_char_tex.orc, 838, 218, 38, 0.25f, 5.0f, anim_time);
}

// G13: 左上晕角 — 暗影骑士 (boss_f5) 大剪影, 出血裁切
void TitleScene::_draw_character_boss_f5() {
    if (_char_tex.boss_f5.id <= 0) return;
    SpriteDef sd; sd.frame_w = 16; sd.frame_h = 16;
    SpriteRenderer::draw_sprite(_char_tex.boss_f5, sd, 0,
        {-30.0f, -34.0f, 110.0f, 110.0f},
        Color{190, 190, 210, 60});   // 深蓝灰剪影
}

// G13: 右前景 Boss 眼部红光脉冲 (精灵已由 draw_char 绘制, 此处只补光效)
void TitleScene::_draw_character_boss_eyes(float floor_y) {
    if (_char_tex.boss_f10.id <= 0) return;
    const float bob = sinf(anim_time * 1.1f) * 1.8f;
    const float size = 128;
    const float bx = 872 - size / 2, by = floor_y + 26 - size + bob;
    const float glow = 0.4f + 0.6f * (0.5f + 0.5f * sinf(anim_time * 3.2f));
    DrawCircle(bx + size * 0.38f, by + size * 0.34f, 3.5f + glow * 2,
               Color{255, 60, 40, (unsigned char)(140 * glow)});
    DrawCircle(bx + size * 0.62f, by + size * 0.34f, 3.5f + glow * 2,
               Color{255, 60, 40, (unsigned char)(140 * glow)});
}

// G13: 底部战利品带 (菜单面板下方, 不挡任何交互)
void TitleScene::_draw_character_loot_band(int sh) {
    const float band_y = sh - 46.0f;
    _draw_loot_item(_char_tex.w_sword,    180, band_y, 56);
    _draw_loot_item(_char_tex.w_spear,    252, band_y - 6, 48);
    _draw_loot_item(_char_tex.w_crossbow, 322, band_y, 52);
    _draw_loot_item(_char_tex.w_dagger,   388, band_y + 2, 44);
    _draw_loot_item(_char_tex.charm,       572, band_y + 2, 44);
    _draw_loot_item(_char_tex.armor,       640, band_y, 46);
    _draw_loot_item(_char_tex.potion_red,  706, band_y - 2, 42);
    _draw_loot_item(_char_tex.potion_blue, 768, band_y + 2, 42);
}

void TitleScene::_draw_characters() {
    auto* tree = get_tree();
    if (!tree) return;
    const int sh = tree->get_height();

    _load_char_tex();
    const float floor_y = sh * 0.78f;
    _draw_character_flanks(floor_y);
    _draw_character_boss_f5();
    _draw_character_boss_eyes(floor_y);
    _draw_character_loot_band(sh);
}

// G13: 背景粒子 (舞台之上的飘浮尘埃)
void TitleScene::_render_dust(int sw, int sh) {
    for (int i = 0; i < 20; i++) {
        const float x = fmodf((float)(i * 127 + 31) * 1.3f + anim_time * 20 * (i % 3 + 1),
                              (float)sw);
        const float y = fmodf((float)(i * 53 + 17), (float)sh);
        DrawCircle(x, y, 1.5f + (i % 3), {60, 60, 100, 100});
    }
}

// G13: 标题 (G10.7-C: 定名「回响深渊」) + 英文副标题
void TitleScene::_render_title(int sw) {
    if (!g_font_loaded) {
        DrawRectangle(sw/2 - 180, 90, 360, 60, {40, 40, 60, 255});
        DrawRectangleLines(sw/2 - 180, 90, 360, 60, {100, 100, 180, 255});
        DrawText("Abyssal Echo", sw/2 - 80, 105, 28, {255, 214, 90, 255});
        return;
    }
    const float pulse = 1.0f + sinf(anim_time * 2) * 0.02f;
    const float title_size = 62 * pulse;
    const float tw = MeasureTextEx(g_font, "回响深渊", title_size, 2).x;
    const float tx = sw/2.0f - tw/2, ty = 96;
    DrawTextEx(g_font, "回响深渊", {tx + 3, ty + 3}, title_size, 2, {0, 0, 0, 160});
    DrawTextEx(g_font, "回响深渊", {tx, ty}, title_size, 2, {255, 214, 90, 255});
    const float sw2 = MeasureTextEx(g_font_small, "ABYSSAL ECHO · 地牢肉鸽", 20, 1).x;
    DrawTextEx(g_font_small, "ABYSSAL ECHO · 地牢肉鸽",
               {sw/2.0f - sw2/2, 168}, 20, 1, {200, 200, 220, 240});
}

// P2-UI: 菜单行高/项高与面板布局 (7 项「局外成长」不再溢出).
static constexpr float kMenuRowH = 38.0f;
static constexpr float kMenuItemH = 34.0f;
static constexpr float kMenuTopPad = 44.0f;   // 标题
static constexpr float kMenuHeaderGap = 28.0f; // 存档行 → 首项

// 面板高度由项数推导, 保证最后一项始终在框内 (底部留 8px).
Rectangle TitleScene::menu_panel_rect(int sw, int item_count) {
    constexpr float pw = 360.0f;
    const float ph = kMenuTopPad + kMenuHeaderGap + item_count * kMenuRowH + 8.0f;
    return {sw / 2.0f - pw / 2.0f, 205.0f, pw, ph};
}

// G13: 菜单面板框 + "选 单" 标题 + 存档状态行 (返回面板 rect 供菜单项复用)
Rectangle TitleScene::_render_menu_frame(int sw, float& y) {
    const Rectangle pr = menu_panel_rect(sw, (int)items.size());
    const float pw = pr.width;
    DrawRectangleRounded(pr, 0.08f, 8, {20, 20, 40, 230});
    DrawRectangleRoundedLines(pr, 0.08f, 8, 2, {100, 100, 180, 255});

    if (g_font_loaded)
        DrawTextEx(g_font_small, "选 单", {pr.x + 14, pr.y + 10}, 24, 1, {200, 200, 255, 255});
    else
        DrawText("Menu", (int)pr.x + 14, (int)pr.y + 12, 24, {200, 200, 255, 255});

    y = pr.y + kMenuTopPad;
    if (g_font_loaded) {
        char buf[64];
        snprintf(buf, sizeof(buf), has_save ? "存档已存在（已解锁第%d层）" : "暂无存档", max_floor);
        const float w = MeasureTextEx(g_font_small, buf, 16, 1).x;
        DrawTextEx(g_font_small, buf, {(float)(pr.x + (pw - w)/2), y}, 16, 1,
                   {160, 160, 160, 255});
    } else {
        DrawText(has_save ? "Save exists" : "No save", (int)pr.x + 60, (int)y, 16,
                 {160, 160, 160, 255});
    }
    y += kMenuHeaderGap;
    return pr;
}

// G13: 菜单项循环 — 鼠标悬停高亮 + hover 音效
// G10.9: 窗口可缩放后物理鼠标 ≠ 960×640 逻辑坐标, 经 blit 矩阵逆映射
void TitleScene::_render_menu_items(const Rectangle& pr, float& y) {
    const float pw = 360;
    const Vector2 mouse = get_tree()->get_mouse_logical();
    int new_hover = -1;
    for (int i = 0; i < (int)items.size(); i++) {
        const auto& mi = items[i];
        const bool disabled = (mi.action == "continue" && !has_save)
                          || (mi.action == "select" && !has_save);
        Color c = disabled ? Color{80, 80, 80, 255} : mi.color;

        Rectangle item_rect = {(float)(pr.x + 40), y, pw - 80, kMenuItemH};
        if (CheckCollisionPointRec(mouse, item_rect) && !disabled) {
            new_hover = i;
            DrawRectangleRounded(item_rect, 0.2f, 6, {60, 60, 110, 140});
            DrawRectangleRoundedLines(item_rect, 0.2f, 6, 1, {160, 160, 220, 200});
            c = {255, 255, 255, 255};
        }

        std::string txt = "[" + mi.key + "] " + (g_font_loaded ? mi.label : mi.action);
        if (g_font_loaded)
            DrawTextEx(g_font_small, txt.c_str(), {(float)(pr.x + 66), y + 8}, 20, 1, c);
        else
            DrawText(txt.c_str(), (int)pr.x + 66, (int)y + 8, 20, c);
        y += kMenuRowH;
    }
    if (new_hover != hover_index) {
        if (new_hover >= 0 && get_tree())
            get_tree()->get_audio()->play_sfx("ui_click", 0.4f);
        hover_index = new_hover;
    }
}

// G13: B12.5 操作说明 (右侧, 半透明方块)
void TitleScene::_render_controls_guide(int sw) {
    if (!g_font_loaded) return;
    const char* lines[] = {
        "操作说明",
        "WASD/方向键 - 移动",
        "空格 - 攻击   1~4 - 技能",
        "E - 交互   B - 背包   F1 - 日志",
        "Shift - 翻滚",
        "R - 圣物   M - 小地图   G - 全屏",
        "ESC - 保存并返回",
    };
    const float guide_x = sw - 260.0f;
    const float guide_y = 70.0f;    // B3: 7 行上移+19px 行距, 末行底 213 < 怪物队列遮挡线 ~218
    const float guide_w = 240.0f;
    const float guide_h = 155.0f;   // B3: 7 行 (原 6 行 165)
    DrawRectangleRounded({guide_x, guide_y, guide_w, guide_h}, 0.06f, 6,
                         Color{15, 15, 30, 200});
    DrawRectangleRoundedLines({guide_x, guide_y, guide_w, guide_h}, 0.06f, 6, 1,
                              Color{70, 70, 100, 180});
    for (int i = 0; i < (int)(sizeof(lines) / sizeof(lines[0])); i++) {
        const Color lc = (i == 0) ? Color{255, 210, 80, 255} : Color{190, 190, 210, 255};
        DrawTextEx(g_font_small, lines[i], {guide_x + 14, guide_y + 8 + i * 19.0f}, 15, 1, lc);
    }
}

// G13: 底部版权
void TitleScene::_render_copyright(int sw, int sh) {
    if (!g_font_loaded) {
        DrawText("Abyssal Echo | ruozhiDIO", sw/2 - 100, sh - 30, 16, {140, 140, 160, 255});
        return;
    }
    const char* college = "重庆大学大数据与软件学院 · 程序设计实训";
    const float w1 = MeasureTextEx(g_font_small, college, 14, 1).x;
    DrawTextEx(g_font_small, college,
               {sw/2.0f - w1/2, (float)(sh - 52)}, 14, 1, {100, 100, 100, 255});
    const char* credit = "回响深渊 Abyssal Echo · 开发者：ruozhiDIO";
    const float w2 = MeasureTextEx(g_font_small, credit, 16, 1).x;
    DrawTextEx(g_font_small, credit,
               {sw/2.0f - w2/2, (float)(sh - 30)}, 16, 1, {150, 150, 170, 255});
}

void TitleScene::_render() {
    ClearBackground(BLACK);
    auto* tree = get_tree();
    if (!tree) return;
    const int sw = tree->get_width(), sh = tree->get_height();

    _draw_stage();          // G10.7-B2: 电影海报舞台层
    _draw_characters();     // G10.7-B3: 左右对峙角色层
    _render_dust(sw, sh);
    _render_title(sw);

    float menu_y = 0;
    const Rectangle pr = _render_menu_frame(sw, menu_y);
    _render_menu_items(pr, menu_y);
    _render_controls_guide(sw);
    _render_copyright(sw, sh);
}

void TitleScene::_input(const InputMap& input) {
    auto* tree = get_tree();
    if (!tree) return;

    if (input.is_action_just_pressed("cancel")) {
        tree->quit();  // 标题画面Esc = 退出游戏
        return;
    }
    // Q4.5: 键盘 → 动作分发 (鼠标点击复用同一路径)
    if (IsKeyPressed(KEY_N)) { _activate("new"); return; }
    if (IsKeyPressed(KEY_C)) { if (has_save) _activate("continue"); return; }
    if (IsKeyPressed(KEY_F)) { _activate("select"); return; }
    if (IsKeyPressed(KEY_M)) { _activate("meta"); return; }
    if (IsKeyPressed(KEY_T)) { _activate("tutorial"); return; }

    // Q4.5: 鼠标点击菜单项
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && hover_index >= 0
        && hover_index < (int)items.size()) {
        _activate(items[hover_index].action);
    }
}
