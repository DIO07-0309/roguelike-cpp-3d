#include "meta_tree_scene.h"
#include "title_scene.h"
#include "scene_tree.h"
#include "meta_progression.h"
#include "rendering/centered_text.h"
#include "game/audio/audio_server.h"
#include "core/logger.h"
#include <cstdio>
#include <cstring>
#include <memory>

extern Font g_font, g_font_small;
extern bool g_font_loaded;

void MetaTreeScene::_ready() {
    name = "MetaTreeScene";
    _node_count = g_meta.node_count();
    _selected = 0;
}

void MetaTreeScene::_process(double delta) {
    if (_feedback_timer > 0) _feedback_timer -= (float)delta;
}

// 前 4 个 (生命力/攻击/初始金币/初始药水) 为基础强化, 其余为战斗与成长.
int MetaTreeScene::_group_of(int node) const {
    const char* id = g_meta.node_at(node).id;
    return (std::strcmp(id, "hp_bonus") == 0 || std::strcmp(id, "atk_bonus") == 0 ||
            std::strcmp(id, "gold_start") == 0 || std::strcmp(id, "potion_start") == 0)
        ? 0 : 1;
}

void MetaTreeScene::_draw_background(int sw) {
    ClearBackground({8, 8, 16, 255});
    for (int i = 0; i < 80; i++) {
        const float t = i / 80.0f;
        DrawRectangle(0, i, sw, 1,
            {(unsigned char)(8 + 14 * t), (unsigned char)(8 + 10 * t),
             (unsigned char)(16 + 30 * t), 255});
    }
}

void MetaTreeScene::_draw_header(int sw) {
    centered_text::draw_big_shadow("META PROGRESSION", sw / 2.0f, 42, 44,
                                   {200, 170, 255, 255}, 160);
    char buf[96];
    std::snprintf(buf, sizeof(buf), "SOUL FRAGMENTS: %d",
                  g_meta.currency().soul_fragments);
    centered_text::draw_big(buf, sw / 2.0f, 96, 26, {255, 220, 90, 255});
}

void MetaTreeScene::_draw_rows(int sw) {
    if (!g_font_loaded) return;
    const float left = sw / 2.0f - 320.0f;
    float y = 142.0f;
    for (int i = 0; i < _node_count; i++) {
        if (i == 0) {
            centered_text::draw_small("— 基础强化 —", sw / 2.0f, y, 16, {150, 150, 190, 255});
            y += 24;
        } else if (_group_of(i) != _group_of(i - 1)) {
            y += 8;
            centered_text::draw_small("— 战斗与成长 —", sw / 2.0f, y, 16, {150, 150, 190, 255});
            y += 24;
        }
        const MetaNode& n = g_meta.node_at(i);
        const int lv = g_meta.node_level(n.id);
        const int cost = g_meta.node_cost(n.id);
        const bool affordable = cost >= 0 && g_meta.currency().soul_fragments >= cost;
        Color c = (cost < 0) ? Color{110, 150, 120, 255}
                : affordable ? Color{235, 225, 255, 255}
                             : Color{140, 130, 150, 255};
        if (i == _selected) {
            DrawRectangleRounded({left - 10, y - 3, 660, 26}, 0.3f, 6, {70, 60, 120, 150});
            c = WHITE;
        }
        char line[224];
        if (cost < 0)
            std::snprintf(line, sizeof(line), "%-5s Lv %d/%d   %-22s  MAX",
                          n.name, lv, n.max_level, n.desc);
        else
            std::snprintf(line, sizeof(line), "%-5s Lv %d/%d   %-22s  下一级 %d",
                          n.name, lv, n.max_level, n.desc, cost);
        DrawTextEx(g_font_small, line, {left, y}, 18, 1, c);
        y += 30;
    }
}

void MetaTreeScene::_draw_footer(int sw, int sh) {
    if (_feedback_timer > 0 && !_feedback.empty())
        centered_text::draw_small(_feedback.c_str(), sw / 2.0f, (float)(sh - 96),
                                  18, {255, 200, 120, 255});
    centered_text::draw_small("↑↓ 选择    Enter 购买    Esc 返回标题",
                              sw / 2.0f, (float)(sh - 56), 16, {170, 170, 190, 255});
}

void MetaTreeScene::_render() {
    const int sw = get_tree()->get_width(), sh = get_tree()->get_height();
    _draw_background(sw);
    _draw_header(sw);
    _draw_rows(sw);
    _draw_footer(sw, sh);
}

void MetaTreeScene::_purchase_selected() {
    if (_selected < 0 || _selected >= _node_count) return;
    const MetaNode& n = g_meta.node_at(_selected);
    const int cost = g_meta.node_cost(n.id);
    if (cost < 0) {
        _feedback = std::string(n.name) + " 已满级";
    } else if (g_meta.currency().soul_fragments < cost) {
        _feedback = "灵魂碎片不足";
    } else if (g_meta.purchase_node(n.id)) {
        _feedback = std::string("升级成功: ") + n.name;
        get_tree()->get_audio()->play_sfx("ui_confirm", 0.5f);
        LOG_INFO("[META-UI] 购买 %s → Lv%d", n.id, g_meta.node_level(n.id));
    } else {
        _feedback = "购买失败 (只读模式?)";
    }
    _feedback_timer = 1.8f;
}

void MetaTreeScene::_input(const InputMap& input) {
    if (get_tree() == nullptr) return;
    if (_node_count > 0) {
        if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S))
            _selected = (_selected + 1) % _node_count;
        if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W))
            _selected = (_selected + _node_count - 1) % _node_count;
        if (input.is_action_just_pressed("confirm")) _purchase_selected();
    }
    if (input.is_action_just_pressed("cancel")) {
        auto ts = std::make_shared<TitleScene>();
        ts->name = "TitleScene";
        get_tree()->change_scene(ts);
        LOG_INFO("天赋树 → 返回标题");
    }
}
