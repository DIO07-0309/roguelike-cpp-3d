#include "player_controller.h"
#include "core/sim/attack_diagnostics.h"  // P3-redesign: 攻击链路诊断 (sim-only, 纯观测)
#include "core/logger.h"      // A4-probe
#include "core/sim/sim_ai.h"  // G15: SIM-LOOT best 诊断 (last_best_action)
#include "scenes/game_scene.h"
#include "player.h"
#include "monster.h"
#include "game_map.h"
#include "combat_system.h"
#include "combat_coordinator.h"
#include "skill.h"
#include "item.h"
#include "vfx_server.h"
#include "challenge_room.h"
#include "combat_feel.h"
#include "weapon_executor.h"   // G9
#include "collision_utils.h"
#include "skill_evolution.h"   // G1
#include "flow_director.h"
#include "input_map.h"
#include "event_system.h"
#include "config.h"
#include "scene_tree.h"
#include "audio_server.h"
#include "ai/player_behavior/player_behavior_recorder.h" // F15.2
#include "reward_manager.h"
#include "systems/first_hint.h"      // G10.8-B4: 首遇提示
#include "relic_progression.h"
#include "rendering3d/combo_geometry.h"  // P3-combo: 攻击特效盖真实判定几何
#include <cmath>
#include <algorithm>

// Batch 3C: sell helper — separated for unit testing
int PlayerController::sell_selected_item(Inventory& inv, Player* player,
                                          int& cursor,
                                          PresentationSystemDirector& pres) {
    int val = inv.sell_item(cursor, player);
    if (val > 0) {
        pres.show_message(("出售获得 " + std::to_string(val) + " Gold").c_str(), 2.0f);
    }
    int item_count = (int)inv.items.size();
    cursor = std::min(cursor, std::max(0, item_count - 1));
    return val;
}

// G27: 层/局状态复位 — tick() 内的步进节流/去抖/采样相位原为函数级 static,
// 跨层跨局累积不重置。_sim_last_step 与 gs.game_time 比较, 而 game_time 在
// enter_floor 归零 → 后续层/后续局的 sim 玩家永久无法移动 (批次 run1+ 与
// 单独跑结果分叉的根因)。PlayerController 是 GameScene 成员, 新局自动拿默认值,
// 跨层残留由此处显式清掉。
void PlayerController::reset_floor_state() {
    _last_move_dir = -1;
    _last_mx = 0.0f;
    _last_my = 0.0f;
    _last_seen_hp = -1;
    _hit_window = 0.0f;
    _sim_last_step = -1.0f;
}

void PlayerController::tick(float dt) {
    if (!_scene || !_scene->player || !_scene->player->combat.is_alive) return;
    _init_behavior_context(dt);
    auto& gs = *_scene;
    _resolve_pending_hit(gs, *gs.player);  // P2-timing: 命中帧到点立即结算

    // ── 移动 ──
    // M4.2: 镜像冻结期间玩家禁移动 (仍 tick 怪物AI与玩家buff)
    if (gs.player_frozen_by_mirror()) { _tick_mirror_frozen(dt); return; }

    if (!gs.inventory_open && !gs.gamble_open && !gs._is_event_running() && !gs._dialogue.active && !gs._quest_log_open) {
        Vector2 move = _resolve_move_input();
        auto& e = gs.player->entity;
        _record_move_state(gs, move.x, move.y);

        bool was_dodging = gs.player->dodge.active();
        gs.player->dodge.tick(dt);
        if (was_dodging) {
            Vector2 d = gs.player->dodge.delta_this_frame();
            _apply_move_delta(gs, true,  d.x);
            _apply_move_delta(gs, false, d.y);                      // 撞墙=既有二分贴墙, 计时照跑
            if (gs.player->dodge.active() && gs.player->dodge.ghost_due())
                gs.player->dodge.push_ghost({e.position.x, e.position.y});
            if (!gs.player->dodge.active())
                _roll_dust(gs, e.rect.x + e.rect.width / 2, e.rect.y + e.rect.height / 2);
        } else {
            _move_normal(gs, move, dt);
        }

        // ── 房间发现 ──
        _discover_rooms(gs);

        // ── 怪物AI ──
        if (gs.time_stop_remaining <= 0) _update_monster_ai(dt);

        // ── 自愈 Lv3 持续回复 ──
        _self_heal_regen(dt);
    }
}

// M1: 每帧刷新行为克隆上下文 (HP 比例/最近敌人距离/技能就绪位)
void PlayerController::_init_behavior_context(float dt) {
    auto& c = *_scene;
    float hp = c.player->combat.max_hp > 0
        ? (float)c.player->combat.current_hp / c.player->combat.max_hp : 0;
    float nearest = 999.0f;
    for (auto& m : c.monsters) {
        if (!m->combat.is_alive) continue;
        float d = hypotf(m->entity.rect.x - c.player->entity.rect.x,
                         m->entity.rect.y - c.player->entity.rect.y) / 32.0f;
        if (d < nearest) nearest = d;
    }
    int mask = 0;
    for (size_t i = 0; i < c.player->skills.active_skills.size() && i < 4; i++)
        if (c.player->skills.active_skills[i]->remaining_cooldown(c.game_time) <= 0.0f)
            mask |= 1 << (int)i;
    g_behavior.set_context(hp, nearest > 900.0f ? -1.0f : nearest, mask);
    // M5: 条件维度 — 朝向 (Direction 枚举) + 近1s受击窗口 (供受压反击学习)
    int hp_now = c.player->combat.current_hp;
    if (_last_seen_hp >= 0 && hp_now < _last_seen_hp) _hit_window = 1.0f;
    _last_seen_hp = hp_now;
    if (_hit_window > 0) _hit_window -= dt;
    if (_hit_window < 0.0f) _hit_window = 0.0f;
    int facing = (int)c.player->direction;
    g_behavior.set_battle_context(facing, _hit_window > 0 ? 1 : 0);
}

void PlayerController::_tick_mirror_frozen(float dt) {
    auto& gs = *_scene;
    if (gs.time_stop_remaining <= 0) {
        int hp_before = gs.player->combat.current_hp;
        gs._update_monsters(dt);
        int dmg_taken = hp_before - gs.player->combat.current_hp;
        if (dmg_taken > 0) {
            gs._boss.dmg_taken += dmg_taken;
            // F15.2: record damage taken
            PlayerAction a;
            a.type = PlayerActionType::TAKE_DAMAGE;
            a.timestamp = (float)gs.game_time; a.floor = gs.current_floor;
            a.pos_x = gs.player->entity.rect.x + gs.player->entity.rect.width/2;
            a.pos_y = gs.player->entity.rect.y + gs.player->entity.rect.height/2;
            a.value = dmg_taken;
            g_behavior.record(a);
        } else if (int heal_amt = gs.player->combat.current_hp - hp_before; heal_amt > 0) {
            g_behavior.on_heal((float)gs.game_time, gs.current_floor, heal_amt);
        }
        if (dmg_taken > 0 && gs.player->combat.is_alive) {
            gs._presentation.damage_floats.push_back({
                gs.player->entity.rect.x + gs.player->entity.rect.width/2,
                gs.player->entity.rect.y - 12, 0.6f, 0.6f, dmg_taken,
                dmg_taken >= 30 ? Color{255, 60, 30, 255} : Color{255, 80, 80, 255}
            });
            float shake = dmg_taken >= 30 ? 12.0f : dmg_taken > 15 ? 5.0f : 2.0f;
            gs._presentation.trigger_shake(shake);
            if (dmg_taken >= 20) gs._presentation.trigger_freeze(0.05f);
            gs.get_tree()->get_audio()->play_sfx("hurt", 0.6f);  // Q4.4
            gs._presentation.trigger_hit_flash();  // Q4.7: 受击红屏
        }
    }
}

Vector2 PlayerController::_resolve_move_input() {
    auto& gs = *_scene;
    Vector2 move = gs.player->handle_input(gs.get_tree()->get_input());
    if (gs._sim_mode) {
        // Q3.1: headless 无真实键盘 — SimAI 决定移动方向与朝向
        InputMap& sm = gs.get_tree()->get_input();
        move.x = gs._is_action_just_pressed(sm, "move_left") ? -1.0f
               : gs._is_action_just_pressed(sm, "move_right") ? 1.0f : 0.0f;
        move.y = gs._is_action_just_pressed(sm, "move_up") ? -1.0f
               : gs._is_action_just_pressed(sm, "move_down") ? 1.0f : 0.0f;
        if (move.y < 0) gs.player->direction = Direction::UP;
        else if (move.y > 0) gs.player->direction = Direction::DOWN;
        else if (move.x < 0) gs.player->direction = Direction::LEFT;
        else if (move.x > 0) gs.player->direction = Direction::RIGHT;
        gs.player->is_moving = (move.x != 0 || move.y != 0);
        if (++_loot_dbg % 240 == 0)
            LOG_INFO("[SIM-LOOT] items=%d best=%s inv=%zu",
                (int)gs.ground_items.size(),
                gs._sim_ai ? gs._sim_ai->last_best_action().c_str() : "?",
                gs.player->inventory.items.size());
    }
    return move;
}

// F15.2: movement state-change detection
void PlayerController::_record_move_state(GameScene& gs, float mx, float my) {
    float dx = mx - _last_mx, dy = my - _last_my;
    _last_mx = mx; _last_my = my;
    if (fabsf(dx) > 200.0f || fabsf(dy) > 200.0f)
        g_behavior.on_dodge((float)gs.game_time, gs.current_floor,
            gs.player->entity.rect.x + gs.player->entity.rect.width/2,
            gs.player->entity.rect.y + gs.player->entity.rect.height/2);
    if (mx == 0 && my == 0) return; // idle
    int dir = (fabsf(mx) > fabsf(my)) ? (mx > 0 ? 1 : 0) : (my > 0 ? 3 : 2);
    if (dir != _last_move_dir) {
        _last_move_dir = dir;
        g_behavior.on_move_state_change((float)gs.game_time, gs.current_floor,
            gs.player->entity.rect.x + gs.player->entity.rect.width/2,
            gs.player->entity.rect.y + gs.player->entity.rect.height/2, dir);
    }
}

// G10.6-B C2: 停靠贴合 — 整步失败改为二分逼近最大合法位移
// 边界: 判定函数 is_rect_walkable 不变, 仅提升移动 resolution 精度
// (原实现停靠间隙 [0,s) 帧间抖动 -> 二分 6 次后 <s/64 稳定贴边)
void PlayerController::_apply_move_delta(GameScene& gs, bool is_x, float delta) {
    auto& e = gs.player->entity;
    float start = is_x ? e.position.x : e.position.y;
    if (is_x) e.position.x += delta; else e.position.y += delta;
    e.sync_rect();
    if (gs.game_map->is_rect_walkable(e.rect)) return;
    float lo = 0.0f, hi = delta;
    for (int i = 0; i < 6; i++) {
        float mid = (lo + hi) * 0.5f;
        if (is_x) e.position.x = start + mid; else e.position.y = start + mid;
        e.sync_rect();
        if (gs.game_map->is_rect_walkable(e.rect)) lo = mid;
        else hi = mid;
    }
    if (is_x) e.position.x = start + lo; else e.position.y = start + lo;
    e.sync_rect();
}

void PlayerController::_move_normal(GameScene& gs, const Vector2& move, float dt) {
    auto& e = gs.player->entity;
    float speed_mul = (gs._tw_speed_boost > 0) ? 1.25f : 1.0f;
    float s = get_effective_speed(gs.player.get()) * speed_mul * dt;
    // G14: R1 接触开门 — try_open_door_toward 此前从未被调用(死代码),
    //       CLOSED 门 is_walkable=false 令移动被拒 → AI BFS(CLOSED可走)
    //       与执行层 rect 判定脱节 → 玩家卡死于 CLOSED 门旁 (door=1 stuck#)
    if ((move.x != 0.0f || move.y != 0.0f))
        gs.game_map->try_open_door_toward(e.rect, move.x, move.y);
    if (gs._sim_mode) {
        // G14b: sim 整格步进 — 半格位置(px=112)使 rect 跨 2 tile,
        //       连续移动(is_rect_walkable 全tile)与 BFS(中心tile)分裂,
            // 玩家永远"走不动". 整格步进后位置恒对齐格点, rect 28px
            //       落单 tile → 决策/执行完全一致. 0.14s/格≈228px/s 同步速.
        if ((move.x != 0.0f || move.y != 0.0f) &&
            gs.game_time - _sim_last_step >= 0.14f) {
            _sim_last_step = gs.game_time;
            float dx = move.x * 32.0f, dy = move.y * 32.0f;
            e.position.x += dx; e.position.y += dy; e.sync_rect();
            sim_step_attempts++;
            if (!gs.game_map->is_rect_walkable(e.rect)) {
                e.position.x -= dx; e.position.y -= dy; e.sync_rect();
                sim_step_rollbacks++;   // P6 诊断: tile BFS 可走但 rect 拒绝 → 玩家原地打转
            }
        }
    } else {
        _apply_move_delta(gs, true,  move.x * s);
        _apply_move_delta(gs, false, move.y * s);
    }
}

void PlayerController::_discover_rooms(GameScene& gs) {
    auto& e = gs.player->entity;
    std::string disc = gs._interact.check_special_discovery(gs.player.get(), gs.game_map.get());
    if (!disc.empty()) { gs._presentation.room_msg = disc; gs._presentation.room_msg_timer = 2.5f; }
    if (gs.game_map && gs.game_map->event_room_index >= 0) {
        auto [tx, ty] = gs.game_map->pixel_to_tile(e.rect.x + e.rect.width/2, e.rect.y + e.rect.height/2);
        if (tx == gs.game_map->event_tile_x && ty == gs.game_map->event_tile_y) {
            if (!gs.game_map->event_triggered) {
                auto ename = event_type_name(gs.game_map->event_type);
                gs._presentation.room_msg = "EVENT: " + std::string(ename);
                gs._presentation.room_msg_timer = 1.8f;
            }
        }
    }
}

void PlayerController::_update_monster_ai(float dt) {
    auto& gs = *_scene;
    int hp_before = gs.player->combat.current_hp;
    gs._update_monsters(dt);
    int dmg_taken = hp_before - gs.player->combat.current_hp;
    if (dmg_taken > 0) {
        gs._boss.dmg_taken += dmg_taken;
        // F15.2: record damage taken
        PlayerAction a;
        a.type = PlayerActionType::TAKE_DAMAGE;
        a.timestamp = (float)gs.game_time; a.floor = gs.current_floor;
        a.pos_x = gs.player->entity.rect.x + gs.player->entity.rect.width/2;
        a.pos_y = gs.player->entity.rect.y + gs.player->entity.rect.height/2;
        a.value = dmg_taken;
        g_behavior.record(a);
    } else if (int heal_amt = gs.player->combat.current_hp - hp_before; heal_amt > 0) {
        g_behavior.on_heal((float)gs.game_time, gs.current_floor, heal_amt);
    }
    if (dmg_taken > 0 && gs.player->combat.is_alive) {
        gs._presentation.damage_floats.push_back({
            gs.player->entity.rect.x + gs.player->entity.rect.width/2,
            gs.player->entity.rect.y - 12, 0.6f, 0.6f, dmg_taken,
            dmg_taken >= 30 ? Color{255, 60, 30, 255} : Color{255, 80, 80, 255}
        });
        float shake = dmg_taken >= 30 ? 12.0f : dmg_taken > 15 ? 5.0f : 2.0f;
        gs._presentation.trigger_shake(shake);
        if (dmg_taken >= 20) gs._presentation.trigger_freeze(0.05f);
        gs.get_tree()->get_audio()->play_sfx("hurt", 0.6f);  // Q4.4
        gs._presentation.trigger_hit_flash();  // Q4.7: 受击红屏
    }
    gs._check_floor_transition();
}

void PlayerController::_self_heal_regen(float dt) {
    auto& gs = *_scene;
    for (auto& sk : gs.player->skills.active_skills) {
        if (auto* h = dynamic_cast<SelfHealSkill*>(sk.get()))
            h->tick_regen(gs.player.get(), dt);
    }
}

void PlayerController::handle_input(const InputMap& input) {
    if (!_scene || !_scene->player) return;
    auto& gs = *_scene;

    if (gs.inventory_open) {
        _handle_inventory_ui(input); return;
    }

    if (gs.gamble_open) { _handle_gamble_ui(input); return; }

    // Batch 3I: Challenge choice UI
    if (gs.challenge_choice_active) { _handle_challenge_choice_ui(input); return; }

    // M4.2: 镜像冻结期间禁攻击/技能/拾取/交互
    if (gs.player_frozen_by_mirror()) return;

    // B3: 翻滚 — UI 早退链与镜像冻结门已被上方 return 覆盖
    if (gs._is_action_just_pressed(input, "dodge"))
        _try_start_dodge(gs, input);

    if (gs._is_action_just_pressed(input,"attack")) _handle_attack();
    else if (gs._is_action_just_pressed(input,"pickup")) _handle_pickup();
    else if (gs._is_action_just_pressed(input,"inventory")) _handle_inventory_open();
    else if (gs._is_action_just_pressed(input,"skill_1")) use_skill(0);
    else if (gs._is_action_just_pressed(input,"skill_2")) use_skill(1);
    else if (gs._is_action_just_pressed(input,"skill_3")) use_skill(2);
    else if (gs._is_action_just_pressed(input,"skill_4")) use_skill(3);
}

    // Q3.10: 武器命中形状朝前 (长枪矩形/扇形) — 攻击前须面向最近目标, 否则原地空挥
    // 实锤: sim 自动装备长枪后 F1 被围, 朝旧方向空挥 180s, 怪血量纹丝不动
void PlayerController::_face_nearest_target() {
    auto& gs = *_scene;
    float px = gs.player->entity.rect.x + gs.player->entity.rect.width/2;
    float py = gs.player->entity.rect.y + gs.player->entity.rect.height/2;
    float bd = 1e18f;
    Direction fd = gs.player->direction;
    for (auto& m : gs.monsters) {
        if (!m || !m->combat.is_alive) continue;
        float dx = m->entity.rect.x + m->entity.rect.width/2 - px;
        float dy = m->entity.rect.y + m->entity.rect.height/2 - py;
        float dd = dx*dx + dy*dy;
        if (dd < bd) {
            bd = dd;
            fd = (fabsf(dx) > fabsf(dy))
                 ? (dx > 0 ? Direction::RIGHT : Direction::LEFT)
                 : (dy > 0 ? Direction::DOWN : Direction::UP);
        }
    }
    gs.player->direction = fd;
}

void PlayerController::_handle_attack() {
    auto& gs = *_scene;
    if (gs._sim_mode) _face_nearest_target();
    player_attack();
}

void PlayerController::_handle_pickup() {
    auto& gs = *_scene;
    if (_try_pickup_door()) return;
    if (_try_pickup_npc()) return;
    if (_try_pickup_event()) return;
    if (_try_pickup_portal()) return;
    _handle_interact_result();
}

bool PlayerController::_try_pickup_door() {
    auto& gs = *_scene;
    // E 键门交互 — 只开 CLOSED 门 (LOCKED 不可开)
    auto [ptx, pty] = gs.game_map->pixel_to_tile(
        gs.player->entity.rect.x + gs.player->entity.rect.width/2,
        gs.player->entity.rect.y + gs.player->entity.rect.height/2);
    constexpr int dx4[] = {0, 0, -1, 1};
    constexpr int dy4[] = {-1, 1, 0, 0};
    for (int i = 0; i < 4; i++) {
        int nx = ptx + dx4[i], ny = pty + dy4[i];
        if (gs.game_map->door_state_at(nx, ny) == DoorState::CLOSED) {
            gs.game_map->set_door_state(nx, ny, DoorState::OPEN);
            gs.on_door_opened();
            gs.get_tree()->get_audio()->play_sfx("door_open", 0.5f);
            return true;
        }
    }
    return false;
}

bool PlayerController::_try_pickup_npc() {
    auto& gs = *_scene;
    // D4 Step4: NPC交互 + D4 Step1: 事件交互 + B8: 特殊房间
    auto [ptx, pty] = gs.game_map->pixel_to_tile(
        gs.player->entity.rect.x + gs.player->entity.rect.width/2,
        gs.player->entity.rect.y + gs.player->entity.rect.height/2);
    for (int i = 0; i < gs._npc_count; i++) {
        int dtx = abs(ptx - gs._npc_tile_x[i]);
        int dty = abs(pty - gs._npc_tile_y[i]);
        if (dtx <= 1 && dty <= 1 && !gs._npc_state[i].finished) {
            gs._current_npc_index = i; gs._start_dialogue(i); return true;
        }
    }
    return false;
}

bool PlayerController::_try_pickup_event() {
    auto& gs = *_scene;
    if (gs.game_map && gs.game_map->event_room_index >= 0 && !gs.game_map->event_triggered) {
        auto [tx, ty] = gs.game_map->pixel_to_tile(
            gs.player->entity.rect.x + gs.player->entity.rect.width/2,
            gs.player->entity.rect.y + gs.player->entity.rect.height/2);
        if (tx == gs.game_map->event_tile_x && ty == gs.game_map->event_tile_y) {
            gs._start_event_presentation(gs.game_map->event_type);
            return true;
        }
    }
    return false;
}

bool PlayerController::_try_pickup_portal() {
    auto& gs = *_scene;
    // Batch 3I: Challenge Room — Portal interaction (portal is on wall OUTSIDE room rect)
    auto [ptx, pty] = gs.game_map->pixel_to_tile(
        gs.player->entity.rect.x + gs.player->entity.rect.width/2,
        gs.player->entity.rect.y + gs.player->entity.rect.height/2);
    // Arena return portal (arena map has no special_rooms, check controller directly)
    if (_try_arena_return_portal(ptx, pty)) return true;
    for (auto& sr : gs.game_map->special_rooms) {
        if (sr.type != SpecialRoomType::CHALLENGE) continue;
        if (gs._challenge.phase() == ChallengePhase::PORTAL_ACTIVE) {
            int dx = abs(ptx - sr.portal_tx);
            int dy = abs(pty - sr.portal_ty);
            if (dx + dy <= 1) {
                if (!gs.challenge_choice_active) {
                    gs.challenge_choice_active = true;
                    gs.challenge_choice_cursor = 0;
                    gs.get_tree()->get_audio()->play_sfx("ui_click", 0.35f);
                }
                return true;
            }
        }
    }
    SpecialRoom* room = gs.game_map->get_special_room_at(ptx, pty);
    // P1-A4-fix: sim 模式禁入赌局面板 — AI 无"关闭面板"决策, 进即永久卡死
    // (v9 探针实锤: gmb=1 后 AI 被面板锁死, 怪在外面磨死 = M4 基线 DEATH_MONSTER 62% 根因)
    if (room && room->type == SpecialRoomType::GAMBLER && !gs._sim_mode) {
            if (!gs.gamble_open) {
                gs.gamble_open = true;
                gs.gamble_cursor = 0;
                gs.get_tree()->get_audio()->play_sfx("ui_click", 0.35f);
            }
            return true;
        }
    return false;
}

bool PlayerController::_try_arena_return_portal(int ptx, int pty) {
    auto& gs = *_scene;
    if (gs._world_mode == WorldMode::CHALLENGE_ARENA &&
        gs._challenge.phase() == ChallengePhase::CLEARED &&
        gs._challenge.return_portal_tx() >= 0) {
        int dx = abs(ptx - gs._challenge.return_portal_tx());
        int dy = abs(pty - gs._challenge.return_portal_ty());
        if (dx + dy <= 1) {
            gs.exit_challenge_arena();
            gs.get_tree()->get_audio()->play_sfx("door_open", 0.6f);
            return true;
        }
    }
    return false;
}

void PlayerController::_handle_interact_result() {
    auto& gs = *_scene;
    std::string result = gs._interact.try_interact(gs.player.get(), gs.game_map.get(), gs.ground_items);
    if (!result.empty()) {
        const bool picked_up = (result.find("拾取: ") == 0);
        // A21-fix: "背包已满" 是失败提示, 不能当成已发奖励记账 (否则 FlowDirector
        // 奖励计时器被清零, 反而更容易立刻再刷奖励)。
        const bool bag_full = (result.find("背包已满") != std::string::npos);
        if (!bag_full) gs._gameplay.flow.mark_reward();
        bool is_relic = (result.find("圣物") != std::string::npos);
        gs._presentation.room_msg = result;
        gs._presentation.room_msg_timer = is_relic ? 3.5f : 2.5f;
        // Q4.3: 拾取音效 + 拾取闪光
        if (picked_up) {
            gs._sim_items_picked++;   // M2-C: 拾取计数 (sim 仪表盘)
            gs.get_tree()->get_audio()->play_sfx("pickup", 0.55f);
            float px = gs.player->entity.rect.x + gs.player->entity.rect.width/2;
            float py = gs.player->entity.rect.y + gs.player->entity.rect.height/2;
            VFXServer vfx;
            vfx.ring(px, py, 22.0f, is_relic ? Color{255,220,80,220} : Color{255,200,120,200}, 2, 0.35f);
            vfx.spark_burst(px, py, 8, is_relic ? Color{255,240,140,230} : Color{255,220,160,210}, 0.30f);
            for (auto& e : vfx.effects) gs.active_effects.push_back(e);
        }
        // D9: 获得圣物 — shake+freeze 仪式感
        if (is_relic && gs._presentation.combat_juice_on) {
            gs._presentation.trigger_shake(CombatFeelSystem::SHAKE_LIGHT);
            gs._presentation.trigger_freeze(CombatFeelSystem::RELIC_PICKUP);
        }
        if (!bag_full && !gs._interact.shown_relic_hint && !gs.player->relics.empty()) {
            gs._interact.shown_relic_hint = true;
            gs._presentation.room_msg = "按 R 可查看圣物面板";
            gs._presentation.room_msg_timer = 2.5f;
        }
    }
}

void PlayerController::_handle_inventory_open() {
    auto& gs = *_scene;
    gs.inventory_open = true; gs.inventory_cursor = 0;
    gs.get_tree()->get_audio()->play_sfx("ui_click", 0.35f);  // Q4.5
}


void PlayerController::_handle_inventory_ui(const InputMap& input) {
    auto& gs = *_scene;
    const int kPage = Inventory::kPageSize;
    int item_count = (int)gs.player->inventory.items.size();
    int max_page = std::max(0, (item_count + kPage - 1) / kPage - 1);
    int page = gs.inventory_cursor / kPage;
    int rel = gs.inventory_cursor % kPage;
    if (gs._is_action_just_pressed(input,"inventory") || gs._is_action_just_pressed(input,"cancel"))
        gs.inventory_open = false;
    else if (IsKeyPressed(KEY_X))
        { gs.player->inventory.equip(gs.inventory_cursor, gs.player.get()); gs.inventory_cursor = std::min(gs.inventory_cursor, std::max(0, (int)gs.player->inventory.items.size() - 1)); }
    else if (IsKeyPressed(KEY_U))
        { gs.player->inventory.use_item(gs.inventory_cursor, gs.player.get()); gs.inventory_cursor = std::min(gs.inventory_cursor, std::max(0, (int)gs.player->inventory.items.size() - 1)); }
    else if (IsKeyPressed(KEY_D))
        { gs.player->inventory.remove(gs.inventory_cursor); gs.inventory_cursor = std::min(gs.inventory_cursor, std::max(0, (int)gs.player->inventory.items.size() - 1)); }
    else if (IsKeyPressed(KEY_T))
        sell_selected_item(gs.player->inventory, gs.player.get(),
                           gs.inventory_cursor, gs._presentation);
    else if (IsKeyPressed(KEY_W) || IsKeyPressed(KEY_UP))
        gs.inventory_cursor = std::max(0, gs.inventory_cursor - 1);
    else if (IsKeyPressed(KEY_S) || IsKeyPressed(KEY_DOWN))
        gs.inventory_cursor = std::min(std::max(0, item_count - 1), gs.inventory_cursor + 1);
    else if (IsKeyPressed(KEY_LEFT) && page > 0)
        gs.inventory_cursor = (page - 1) * kPage + rel;
    else if (IsKeyPressed(KEY_RIGHT) && page < max_page)
        gs.inventory_cursor = std::min((page + 1) * kPage + rel, item_count - 1);
    return;
}

void PlayerController::_handle_gamble_ui(const InputMap& input) {
    auto& gs = *_scene;
    if (gs._is_action_just_pressed(input,"inventory") || gs._is_action_just_pressed(input,"cancel")) {
        gs.gamble_open = false;
        gs.get_tree()->get_audio()->play_sfx("ui_click", 0.35f);
    } else if (gs._is_action_just_pressed(input,"pickup")) {
        _gamble_spin();
    }
    return;
}

void PlayerController::_gamble_spin() {
    auto& gs = *_scene;
    // E key: spin
    constexpr int kGambleCost = 20;
    if (gs.player->gold < kGambleCost) {
        gs.gamble_result_msg = "金币不足！需要 " + std::to_string(kGambleCost) + " 金币。";
        gs.gamble_result_timer = 2.0f;
        gs.get_tree()->get_audio()->play_sfx("ui_click", 0.35f);
    } else {
        gs.player->spend_gold(kGambleCost);
        int roll = rng() % 100;
        if (roll < 65) {
            // 65% Equipment
            auto item = generate_random_item();
            if (item && RewardManager::grant_item(*gs.player, item))
                gs.gamble_result_msg = "运气不错！获得了 " + item->get_description();
            else
                gs.gamble_result_msg = "赌徒摊手：今天没货了。";
        } else if (roll < 85) {
            // 20% Key
            RewardManager::grant_key(*gs.player, 1);
            gs.gamble_result_msg = "获得了一把钥匙！";
            first_hint(gs, "gold_key", "钥匙可开启锁门与宝箱", "按 E 交互，留意地图上的门");
        } else if (roll < 95) {
            // 10% Gold return
            RewardManager::grant_gold(*gs.player, 10);
            gs.gamble_result_msg = "获得 10 金币！";
        } else _gamble_relic_reward();
        gs.gamble_result_timer = 2.5f;
        gs.get_tree()->get_audio()->play_sfx("pickup", 0.55f);
    }
}

void PlayerController::_gamble_relic_reward() {
    auto& gs = *_scene;
    // 5% RUN Relic
    auto all_ids = get_all_relic_ids();
    std::vector<std::string> candidates;
    for (auto& id : all_ids)
        if (!player_has_relic(gs.player.get(), id))
            candidates.push_back(id);
    if (!candidates.empty()) {
        std::string chosen = candidates[rng() % candidates.size()];
        if (RewardManager::grant_relic(*gs.player, chosen, PersistenceScope::RUN)) {
            const RelicDef* def = get_relic_def(chosen);
            gs.gamble_result_msg = def ? ("RELIC:" + def->name) : "获得了一件圣物！";
        } else {
            RewardManager::grant_key(*gs.player, 1);
            gs.gamble_result_msg = "圣物库已满，获得钥匙作为替代。";
        }
    } else {
        RewardManager::grant_key(*gs.player, 1);
        gs.gamble_result_msg = "圣物库已满，获得钥匙作为替代。";
    }
}

void PlayerController::_handle_challenge_choice_ui(const InputMap& input) {
    auto& gs = *_scene;
    if (gs._is_action_just_pressed(input, "ui_up")) {
        gs.challenge_choice_cursor = (gs.challenge_choice_cursor + 1) % 2;
        gs.get_tree()->get_audio()->play_sfx("ui_click", 0.35f);
    }
    if (gs._is_action_just_pressed(input, "ui_down")) {
        gs.challenge_choice_cursor = (gs.challenge_choice_cursor + 1) % 2;
        gs.get_tree()->get_audio()->play_sfx("ui_click", 0.35f);
    }
    if (gs._is_action_just_pressed(input, "confirm") || gs._is_action_just_pressed(input, "interact")) {
        if (gs.challenge_choice_cursor == 0) {
            // Start challenge
            if (gs._challenge.consume_key_for_challenge(*gs.player)) {
                gs.enter_challenge_arena();
                gs.get_tree()->get_audio()->play_sfx("door_open", 0.6f);
            } else {
                gs._presentation.room_msg = "需要钥匙才能开启挑战。";
                gs._presentation.room_msg_timer = 2.0f;
            }
        }
        gs.challenge_choice_active = false;
        gs.get_tree()->get_audio()->play_sfx("ui_click", 0.35f);
    }
    if (gs._is_action_just_pressed(input, "cancel")) {
        gs.challenge_choice_active = false;
        gs.get_tree()->get_audio()->play_sfx("ui_click", 0.35f);
    }
    return;
}


void PlayerController::player_attack() {
    if (!_scene) return;
    auto& gs = *_scene;
    auto& p = *gs.player;

    if (!p.combat.is_alive) return;

    // 收官: 攻击范围内未点燃的木桶 → 点燃 (近战/武器攻击均可引爆)
    Rectangle attack_zone = p.entity.rect;
    attack_zone.x -= PLAYER_ATTACK_RANGE;       attack_zone.y -= PLAYER_ATTACK_RANGE;
    attack_zone.width  += 2.0f * PLAYER_ATTACK_RANGE;
    attack_zone.height += 2.0f * PLAYER_ATTACK_RANGE;
    gs._try_trigger_barrel_near(attack_zone);

    // ── G9/P1-C7-A: Weapon-driven attack via WeaponExecutor (空手/持械统一轨) ──
    // P1-C7-A B方案: fist recovery=0.5 与 legacy ATTACK_COOLDOWN 完全等值,
    // range=1.5 tile = 48px 与 PLAYER_ATTACK_RANGE 数学等价 — 节奏保持迁移
    if (p.weapon.current_def()) {
        _weapon_attack(gs, p);
        return;
    }
}

// ── G9: process one attack result (damage float + feedback + kill) ──
void PlayerController::_process_weapon_result(GameScene& gs, Player& p,
    const WeaponAttackResult& r)
{
    if (gs.time_stop_remaining > 0) {
        // P1-C4-fix(UAF): instance_id 代替裸指针 — 时停中目标可被释放
        gs.pending_damage.emplace_back(r.target->instance_id, r.damage);
        return;
    }
    // P0-B: _resolve_one 已施加 take_damage，此处不再重复
    // 仅保留 VFX (damage float) + kill 处理
    Color dc = r.is_crit ? Color{255, 220, 30, 255}
             : dmg_color_for(r.damage, false, false);
    gs._presentation.damage_floats.push_back({
        r.hit_point.x, r.hit_point.y,
        r.is_crit ? 0.85f : 0.6f,
        r.is_crit ? 0.85f : 0.6f, r.damage, dc
    });
    (void)p;
    if (r.is_killing_blow) _kill_target(gs, r.target);
}

// ── G9: Weapon-driven attack (new path) ──
// G31-D: weapon VFX/post-hit context (param bundle, avoids 10-param passing)
struct WeaponVFXContext {
    GameScene& gs;
    VFXServer& vfx;
    Player& player;
    float px, py;
    int stage;
    const AttackGeometry& geo;
    float fwd_x, fwd_y;
    const std::vector<WeaponAttackResult>& results;
};

// P3-redesign: 攻击链路诊断采样 (sim-only, 纯观测). reach/shape 用 execute 前 stage 推导,
// 与决策期 _evaluate_attack 同源 (execute 推进 combo 后 current_range 会变到下一段).
void PlayerController::_record_attack_diag(GameScene& gs, const Player& p, int stage,
        const std::vector<WeaponAttackResult>& results, bool can_attack) {
    if (!gs._sim_mode) return;
    const WeaponDef* def = p.weapon.current_def();
    const bool valid_stage = def && stage >= 0 && stage < def->stage_count;
    const float reach = valid_stage ? std::max(def->stages[stage].range, 1.5f) * 32.0f : 48.0f;
    const bool crossbow = (p.weapon.weapon_type() == WeaponType::CROSSBOW);
    const int shape = valid_stage ? (int)def->stages[stage].hit_shape : (int)HitShape::CIRCLE;
    int dmg = 0;
    for (const auto& r : results) dmg += r.damage;
    float best = 1e18f;
    const float px = p.entity.rect.x + p.entity.rect.width / 2;
    const float py = p.entity.rect.y + p.entity.rect.height / 2;
    for (const auto& m : gs.monsters) {
        if (!m || !m->combat.is_alive) continue;
        float dx = m->entity.rect.x + m->entity.rect.width / 2 - px;
        float dy = m->entity.rect.y + m->entity.rect.height / 2 - py;
        best = std::min(best, std::sqrt(dx * dx + dy * dy));
    }
    const float ratio = best < 1e17f ? best / reach : -1.0f;
    attack_diag_record(can_attack, (int)results.size(), dmg, ratio, crossbow, shape);
}

// G9: 按武器类型分派 per-weapon VFX (从 _weapon_attack 抽出, 守 ≤40 行)
void PlayerController::_dispatch_weapon_vfx(const WeaponVFXContext& ctx, int weapon_type) {
    switch (static_cast<WeaponType>(weapon_type)) {
    case WeaponType::FIST:     _vfx_fist(ctx); break;
    case WeaponType::DAGGER:   _vfx_dagger(ctx); break;
    case WeaponType::SWORD:    _vfx_sword(ctx); break;
    case WeaponType::NUNCHAKU: _vfx_nunchaku(ctx); break;
    case WeaponType::SPEAR:    _vfx_spear(ctx); break;
    case WeaponType::CROSSBOW: _vfx_crossbow(ctx); break;
    default: break;
    }
}

// P1: 空挥震幅取武器配置 (已归一化 1.5~2.8, 严格低于命中档).
static float _whiff_shake(const WeaponDef* def, int stage) {
    if (!def || stage < 0 || stage >= def->stage_count) return 2.0f;
    return def->stages[stage].camera_shake;
}

// P1: 按 stage 配方叠加武器专属特效; 几何半径钳到真实判定 range.
static void _play_weapon_recipe(VFXServer& vfx, const WeaponDef* def, int stage,
                                float px, float py, Direction dir, float range_px) {
    if (!def || stage < 0 || stage >= def->stage_count) return;
    const std::string& recipe = def->stages[stage].vfx_recipe;
    if (!recipe.empty()) vfx.play_recipe_scaled(recipe.c_str(), px, py, dir, range_px);
}
// P2-timing: 按下只启动时序 (伤害在 hit_frame 由 _resolve_pending_hit 结算).
void PlayerController::_weapon_attack(GameScene& gs, Player& p) {
    const WeaponDef* def = p.weapon.current_def();
    if (!def) return;
    const int stage = p.weapon.combo_index();
    if (stage < 0 || stage >= def->stage_count) return;
    // 未就绪 (含上一击命中未结算) 直接忽略, 否则会不断重置 pending 导致永远不出伤.
    const bool ready = p.weapon.can_attack(gs.game_time);
    _pending_diag_can_attack = gs._sim_mode && ready;
    if (!ready) return;
    _pending_stage = stage;
    p.weapon.begin_attack(def->stages[stage], gs.game_time, p.direction);
}

// P2-timing: 命中帧结算 — 复用原 execute 全链路, 用按下瞬间的段位/朝向.
void PlayerController::_resolve_pending_hit(GameScene& gs, Player& p) {
    if (!p.weapon.has_pending_hit()) return;
    const Direction dir = p.weapon.pending_hit_dir();
    const int stage = (_pending_stage >= 0) ? _pending_stage : p.weapon.combo_index();
    p.weapon.consume_pending_hit();   // 一次性: 防同帧双结算
    std::vector<Monster*> mlist;
    for (auto& m : gs.monsters) mlist.push_back(m.get());
    auto results = WeaponExecutor::execute(&p, mlist, gs.game_time,
        gs.get_tree()->get_audio(), &gs.projectiles, gs.game_map.get(),
        (int)dir, true);
    _record_attack_diag(gs, p, stage, results, _pending_diag_can_attack);
    p.combo.hit(gs.game_time);
    p._last_attack_time = gs.game_time;
    _play_hit_feedback(gs, p, stage, results);
    _pending_stage = -1;
}

// P2-timing: 命中反馈 (震屏 + 武器 VFX + 流派配方 + 真实几何).
void PlayerController::_play_hit_feedback(GameScene& gs, Player& p, int stage,
        const std::vector<WeaponAttackResult>& results) {
    gs._presentation.trigger_shake(_whiff_shake(p.weapon.current_def(), stage) *
        gs._presentation.get_theme().camera.shake_scale);
    VFXServer vfx;
    const float px = p.entity.rect.x + p.entity.rect.width / 2;
    const float py = p.entity.rect.y + p.entity.rect.height / 2;
    const WeaponDef* def = p.weapon.current_def();
    const WeaponType wt = def ? def->type : WeaponType::FIST;
    AttackGeometry stage_geo{};
    _compute_stage_geometry(p, def, stage_geo);
    WeaponVFXContext ctx{gs, vfx, p, px, py, stage, stage_geo,
                         stage_geo.direction.x, stage_geo.direction.y, results};
    _dispatch_weapon_vfx(ctx, (int)wt);
    _play_weapon_recipe(vfx, def, stage, px, py, p.direction, stage_geo.range_px);
    stamp_weapon_geometry(vfx.effects, stage_geo);
    for (auto& e : vfx.effects) gs.active_effects.push_back(e);
    if (!results.empty()) _apply_post_hit(ctx);
}

void PlayerController::_compute_stage_geometry(Player& p, const WeaponDef* def, AttackGeometry& geo) {
    // G10.5-B: SSOT 几何 — 与 executor execute() 同公式推导当段判定几何
    // 空挥(results 空)也要画真实攻击空间; 命中特效另用 r.geometry/r.hit_point
    float px = p.entity.rect.x + p.entity.rect.width/2;
    float py = p.entity.rect.y + p.entity.rect.height/2;
    geo.origin = {px, py};
    float geo_fwd_x = (p.direction == Direction::RIGHT) ? 1.0f
                     : (p.direction == Direction::LEFT) ? -1.0f : 0.0f;
    float geo_fwd_y = (p.direction == Direction::DOWN) ? 1.0f
                     : (p.direction == Direction::UP) ? -1.0f : 0.0f;
    geo.direction = {geo_fwd_x, geo_fwd_y};
    if (def) {
        const AttackStageDef& geo_st = p.weapon.current_stage();
        geo.shape = geo_st.hit_shape;
        geo.range_px = geo_st.range * TILE_SIZE;
        if (p.weapon.combo_index() == 2 && def->stage_count >= 3) {
            if (def->affix.type == "range_boost")
                geo.range_px *= (1.0f + def->affix.value);
            if (def->legendary_effect == "sword_wave")
                geo.range_px *= 1.3f;
        }
        geo.width_px = (geo_st.hit_shape == HitShape::SECTOR)
            ? geo_st.width : geo_st.width * TILE_SIZE;
    }
}

void PlayerController::_vfx_fist(const WeaponVFXContext& ctx) {
    ctx.vfx.ring(ctx.px, ctx.py, 28.0f, {200,200,200,180}, 2, 0.25f);
    ctx.vfx.spark_burst(ctx.px, ctx.py, 5, {220,220,200,180}, 0.22f);
}

void PlayerController::_vfx_dagger(const WeaponVFXContext& ctx) {
    // G10.5-B: 视觉=判定 x1.1 表现边缘 (SECTOR rpx/弧半径)
    float dag_r = ctx.geo.range_px * 1.1f;
    Color dc = {220,180,80,230};
    if (ctx.stage == 0) {
        ctx.vfx.slash_arc_1(ctx.px, ctx.py, ctx.player.direction, dag_r, dc, 0.30f);
        ctx.vfx.spark_burst(ctx.px, ctx.py, 4, dc, 0.25f);
    } else if (ctx.stage == 1) {
        ctx.vfx.slash_arc_2(ctx.px, ctx.py, ctx.player.direction, dag_r * 1.1f, {240,200,60,220}, 0.32f);
        ctx.vfx.spark_burst(ctx.px + 20, ctx.py - 10, 5, {240,200,80,200}, 0.28f);
    } else {
        // CAPSULE: beam 长 = 判定 length, 视觉忠实覆盖突刺距离
        float tx = ctx.px + ctx.fwd_x * ctx.geo.range_px;
        float ty = ctx.py + ctx.fwd_y * ctx.geo.range_px;
        ctx.vfx.pierce_beam_3(ctx.px, ctx.py, tx, ty, {255,150,40,230}, 0.30f);
        for (auto& r : ctx.results) {
            ctx.vfx.ring(r.hit_point.x, r.hit_point.y, 22.0f, {255,140,30,220}, 2, 0.35f);
            ctx.vfx.explosion(r.hit_point.x, r.hit_point.y, 24.0f, {255,160,40,200}, 8, 0.32f);
        }
    }
}

void PlayerController::_vfx_sword(const WeaponVFXContext& ctx) {
    // G10.5-B: 全段视觉忠实判定几何
    if (ctx.stage == 0) {
        // RECTANGLE: 弧心 = 盒中心前移 length/2 (与 hit_detect_rectangle 同公式)
        float fx = ctx.px + ctx.fwd_x * ctx.geo.range_px * 0.5f;
        float fy = ctx.py + ctx.fwd_y * ctx.geo.range_px * 0.5f;
        ctx.vfx.smash_impact_1(ctx.px, ctx.py, 30.0f, {180,180,140,180}, 0.30f);
        ctx.vfx.slash_arc_1(fx, fy, ctx.player.direction, ctx.geo.range_px * 1.1f,
                       {200,200,100,230}, 0.35f);
        ctx.vfx.smoke_puff(ctx.px, ctx.py, 16.0f, {140,130,100,120}, 4, 0.40f);
        for (auto& r : ctx.results) {
            ctx.vfx.hit_flash(r.hit_point.x, r.hit_point.y, 14.0f);
            ctx.vfx.spark_burst(r.hit_point.x, r.hit_point.y, 4, {230,230,200,220}, 0.22f);
        }
    } else if (ctx.stage == 1) {
        // SECTOR: 弧半径 = rpx x1.1
        ctx.vfx.slash_arc_2(ctx.px, ctx.py, ctx.player.direction, ctx.geo.range_px * 1.1f,
                       {220,220,120,220}, 0.38f);
        ctx.vfx.slash_arc_1(ctx.px + ctx.fwd_x * 12, ctx.py + ctx.fwd_y * 12 - 10, ctx.player.direction,
                       ctx.geo.range_px * 0.9f, {200,200,80,200}, 0.32f);
        ctx.vfx.spark_burst(ctx.px, ctx.py, 10, {200,200,100,220}, 0.35f);
        for (auto& r : ctx.results) {
            ctx.vfx.hit_flash(r.hit_point.x, r.hit_point.y, 18.0f);
            ctx.vfx.spark_burst(r.hit_point.x, r.hit_point.y, 6, {240,220,120,220}, 0.25f);
        }
    } else {
        // CAPSULE: 冲击波半径 = length + radius (覆盖前伸判定)
        float sw_r = ctx.geo.range_px + ctx.geo.width_px;
        ctx.vfx.smash_impact_3(ctx.px, ctx.py, sw_r, {220,200,80,200}, 0.55f);
        ctx.vfx.explosion(ctx.px, ctx.py, sw_r * 0.45f, {240,220,100,220}, 14, 0.45f);
        ctx.vfx.smoke_puff(ctx.px, ctx.py, 24.0f, {160,140,100,140}, 6, 0.50f);
        // G10.4-B Fix3: stage2 终结感 — flash 加长, 命中爆炸增强
        ctx.vfx.flash(ctx.px, ctx.py, 20.0f, {255,240,200,200}, 0.18f);
        for (auto& r : ctx.results) {
            ctx.vfx.ring(r.hit_point.x, r.hit_point.y, 28.0f, {240,200,60,200}, 3, 0.40f);
            ctx.vfx.explosion(r.hit_point.x, r.hit_point.y, 20.0f, {255,220,120,230}, 12, 0.30f);
        }
    }
}

void PlayerController::_vfx_nunchaku(const WeaponVFXContext& ctx) {
    Color nc = {220,160,80,220};
    if (ctx.stage == 0) {
        // G10.5-B: 弧半径 = CAPSULE 判定 length x1.1 (忠实 134px 前伸)
        ctx.vfx.whip_arc_1(ctx.px, ctx.py, ctx.player.direction, ctx.geo.range_px * 1.1f, nc, 0.30f);
        ctx.vfx.spark_burst(ctx.px, ctx.py, 6, nc, 0.28f);
    } else if (ctx.stage == 1) {
        ctx.vfx.whip_arc_2(ctx.px, ctx.py, ctx.player.direction, ctx.geo.range_px * 1.1f,
                       {240,180,60,220}, 0.33f);
        ctx.vfx.whip_arc_1(ctx.px - 20, ctx.py + 10, (Direction)(((int)ctx.player.direction + 2) % 4),
            ctx.geo.range_px * 0.8f, {200,140,50,180}, 0.28f);
        ctx.vfx.ring(ctx.px, ctx.py, 40.0f, nc, 1, 0.30f);
    } else {
        // G10.5-B P1-3: s2 = CIRCLE 判定 128px + 追踪 192px —
        // 攻击范围 ring 让玩家看到真实打击半径 (原 32px pulse 严重不足)
        ctx.vfx.whip_arc_3(ctx.px, ctx.py, ctx.player.direction, ctx.geo.range_px, {255,200,80,200}, 0.35f);
        ctx.vfx.ring(ctx.px, ctx.py, ctx.geo.range_px, {255,200,80,200}, 3, 0.35f);
        for (auto& r : ctx.results) {
            ctx.vfx.ring(r.hit_point.x, r.hit_point.y, 20.0f, {240,160,40,200}, 2, 0.30f);
        }
    }
}

void PlayerController::_vfx_spear(const WeaponVFXContext& ctx) {
    // G10.5-B P1-1/P1-2: 突刺视觉必须覆盖 224px 判定 —
    // thrust trail (半程 beam) + attack-range beam (全程) + 命中点特效
    Color sc = {80,170,255,255};
    float sp_len = ctx.geo.range_px;
    float tip_x = ctx.px + ctx.fwd_x * sp_len;
    float tip_y = ctx.py + ctx.fwd_y * sp_len;
    // 全长突刺轨迹: 玩家 → 判定最远端
    if (ctx.stage == 0) {
        ctx.vfx.pierce_beam_1(ctx.px, ctx.py, tip_x, tip_y, {100,180,255,180}, 0.22f);
    } else if (ctx.stage == 1) {
        ctx.vfx.pierce_beam_2(ctx.px, ctx.py, tip_x, tip_y, {100,180,255,200}, 0.25f);
    } else {
        ctx.vfx.pierce_beam_3(ctx.px, ctx.py, tip_x, tip_y, {120,200,255,220}, 0.30f);
    }
    for (auto& r : ctx.results) {
        // 命中特效落实际 hit_point (B3: 玩家→命中点连线+爆点)
        ctx.vfx.beam(ctx.px, ctx.py, r.hit_point.x, r.hit_point.y, sc, 0.40f);
        ctx.vfx.beam(ctx.px - 2, ctx.py - 2, r.hit_point.x - 2, r.hit_point.y - 2,
            {60,150,240,200}, 0.38f);
        ctx.vfx.ring(r.hit_point.x, r.hit_point.y, 20.0f, sc, 2, 0.32f);
        ctx.vfx.spark_burst(r.hit_point.x, r.hit_point.y, 4, {80,170,255,230}, 0.28f);
        if (ctx.stage >= 1) {
            ctx.vfx.explosion(r.hit_point.x, r.hit_point.y, 22.0f, {80,150,255,200}, 8, 0.32f);
            ctx.vfx.lightning(ctx.px, ctx.py, r.hit_point.x, r.hit_point.y, 3,
                {80,160,255,220}, 0.25f);
        }
    }
    if (ctx.stage >= 2) {
        // s2 特殊段: SECTOR 192px ±30° ×10击 — 范围 ring 可视化扇形半径
        ctx.vfx.ring(ctx.px, ctx.py, ctx.geo.range_px, {80,160,255,160}, 3, 0.40f);
        ctx.vfx.flash(ctx.px, ctx.py, 16.0f, {100,180,255,180}, 0.10f);
    }
}

void PlayerController::_vfx_crossbow(const WeaponVFXContext& ctx) {
    // G10.5-B P1-5: 删除与飞行弹体无关的脚下 recipe (弹体 pos 本身是 SSOT 视觉)
    // 仅保留发射口小尺寸反馈: muzzle flash + 短 ring
    if (ctx.stage == 0) {
        ctx.vfx.bolt_spread_1(ctx.px, ctx.py, ctx.px + ctx.fwd_x * 50, ctx.py + ctx.fwd_y * 50,
               {255,220,150,200}, 0.10f);
    } else if (ctx.stage == 1) {
        ctx.vfx.bolt_spread_2(ctx.px, ctx.py, ctx.px + ctx.fwd_x * 60, ctx.py + ctx.fwd_y * 60,
               {255,200,100,220}, 0.12f);
    } else {
        // 第三段强力一击 - 多重特效
        // 主光束（超粗）
        ctx.vfx.effects.push_back({"bolt_spread_3_beam", ctx.px, ctx.py, 0, 
                               {255,255,240,255}, 0.20f, 0, ctx.player.direction,
                               ctx.px + ctx.fwd_x * 80, ctx.py + ctx.fwd_y * 80, 1});
        // 副光束（扩散散射）
        ctx.vfx.effects.push_back({"bolt_spread_3_spread_1", ctx.px, ctx.py, 0,
                               {255,240,150,220}, 0.18f, 0, ctx.player.direction,
                               ctx.px + ctx.fwd_x * 80 - 40, ctx.py + ctx.fwd_y * 80, 1});
        ctx.vfx.effects.push_back({"bolt_spread_3_spread_2", ctx.px, ctx.py, 0,
                               {255,240,150,220}, 0.18f, 0, ctx.player.direction,
                               ctx.px + ctx.fwd_x * 80 + 40, ctx.py + ctx.fwd_y * 80, 1});
        ctx.vfx.effects.push_back({"bolt_spread_3_spread_3", ctx.px, ctx.py, 0,
                               {255,240,150,220}, 0.18f, 0, ctx.player.direction,
                               ctx.px + ctx.fwd_x * 80, ctx.py + ctx.fwd_y * 80 + 40, 1});
        // 中央爆炸球
        ctx.vfx.effects.push_back({"bolt_spread_3", ctx.px, ctx.py, 0,
                               {255,255,220,255}, 0.25f, 0, ctx.player.direction,
                               ctx.px + ctx.fwd_x * 80, ctx.py + ctx.fwd_y * 80, 1});
        // 命中爆炸
        ctx.vfx.effects.push_back({"bolt_spread_3_hit", ctx.px + ctx.fwd_x * 80, ctx.py + ctx.fwd_y * 80, 0,
                               {255,255,255,255}, 0.15f, 0, ctx.player.direction,
                               ctx.px + ctx.fwd_x * 80, ctx.py + ctx.fwd_y * 80, 1});
        // 地面冲击圈
        ctx.vfx.ring(ctx.px, ctx.py, 30.0f, {255,200,100,200}, 2, 0.40f);
    }
}

// 聚合命中结果取最高等级 (KILL > CRITICAL > HEAVY > LIGHT), 单次触发不叠加。
// 等级表本体在 CombatFeelSystem::hit_feel_for (公共头, 可被单元测试直接钉住),
// 这里只负责把 ctx 里的多个命中结果折叠成 3 个布尔/段位输入。
float PlayerController::_hit_feel_seconds(const WeaponVFXContext& ctx, float& shake) const {
    bool has_kill = false, has_crit = false;
    for (auto& r : ctx.results) {
        if (r.is_killing_blow) has_kill = true;
        if (r.is_crit)         has_crit = true;
    }
    float freeze_seconds = 0.0f;
    CombatFeelSystem::hit_feel_for(has_kill, has_crit, ctx.stage, freeze_seconds, shake);
    return freeze_seconds;
}

void PlayerController::_apply_post_hit(const WeaponVFXContext& ctx) {
    // G10.8-B4: 首次三段重击教学 (stage2 命中时; 跨 run 一次)
    if (ctx.stage == 2) {
        first_hint(ctx.gs, "combo_stage3",
                   "三段连击完成!", "连续普攻: 轻→强→最重, 第三段伤害最高");
        // P3-combo 切片3: 三段命中专属飘字 (复用 DamageFloat.label 绘制路径, 零签名改动).
        for (const auto& r : ctx.results) {
            ctx.gs._presentation.spawn_label(r.hit_point.x, r.hit_point.y - 22.0f,
                                             "重击!", Color{255, 90, 40, 255}, 0.55f);
        }
    }

    ctx.gs._gameplay.flow.mark_combat();
    ctx.gs._boss.behavior.memory.record_attack();
    ctx.gs._boss.replay_mem.melee_hits++;

    // G10.4-B Fix1: 命中结果驱动的分级 HitStop + 命中音
    float shake = 0.0f;
    float freeze_t = _hit_feel_seconds(ctx, shake);
    if (freeze_t > 0.0f) ctx.gs._presentation.trigger_freeze(freeze_t);
    // 屏震按流派主题缩放 (火 1.3 / 冰 0.8 / 影 0.7…), 让 Build 手感有区分度
    if (shake > 0.0f)
        ctx.gs._presentation.trigger_shake(
            shake * ctx.gs._presentation.get_theme().camera.shake_scale);
    // G40: 流派签名命中音 (BuildTheme::audio.hit_sfx, 此前死数据)
    // 原硬编码 "hit" — 近战系 signature 本就是 melee/slash, 法师系 bolt,
    // 换成"跟着 Build 走"后每个流派的普攻听感可辨
    if (auto* audio = ctx.gs.get_tree()->get_audio())
        audio->play_sfx(ctx.gs._presentation.get_theme().audio.hit_sfx);

    for (auto& r : ctx.results) {
        ctx.gs._boss.dmg_done += r.damage;
        _process_weapon_result(ctx.gs, ctx.player, r);
    }
}

// ── Helper: kill a target and remove from monster list ──
void PlayerController::_kill_target(GameScene& gs, Monster* target) {
    gs._on_monster_killed(target);
    auto it = std::find_if(gs.monsters.begin(), gs.monsters.end(),
        [target](auto& m) { return m.get() == target; });
    if (it != gs.monsters.end()) gs.monsters.erase(it);
}

void PlayerController::use_skill(int index) {
    if (!_scene) return;
    auto& gs = *_scene;

    gs._boss.behavior.memory.record_skill();
    bool was_heavy = gs.player->consume_heavy_combo();

    if (index >= 0 && index < (int)gs.player->skills.active_skills.size()
        && dynamic_cast<TheWorldSkill*>(gs.player->skills.active_skills[index].get()))
        gs._tw_evo_level = gs.player->skills.active_skills[index]->evolution_level;

    CombatCoordinator::use_skill(index, gs.player.get(), gs.monsters, gs.game_map.get(),
        gs.active_effects, gs.get_tree()->get_audio(), gs.game_time,
        gs.time_stop_remaining, gs.pending_damage, was_heavy);

    // G10.8-B4: 首次技能冷却教学 (放完技能后提示看蓝条)
    if (!gs._sim_mode)
        first_hint(gs, "skill_cooldown",
                   "技能进入冷却", "技能栏下方的蓝色进度条恢复后才能再次释放");

    if (was_heavy) {
        gs._presentation.trigger_shake(10.0f);
        gs._presentation.trigger_freeze(0.06f);
        gs._presentation.room_msg = "SKILL CHAIN!";
        gs._presentation.room_msg_timer = 0.8f;
    }
    if (!was_heavy) gs.player->combo.timer = ComboState::WINDOW;

    // G1: 每次技能使用后检查进化条件
    SkillEvolutionManager::check_unlock(gs.player.get());

    auto it = gs.monsters.begin();
    while (it != gs.monsters.end()) {
        if (!(*it)->combat.is_alive) {
            gs._on_monster_killed((*it).get());
            it = gs.monsters.erase(it);
        } else ++it;
    }
}

// B3: 起翻 — 方向键优先(斜向归一)/无键取面朝; 成功后显式喂 Mirror DODGE 采集
void PlayerController::_try_start_dodge(GameScene& gs, const InputMap& input) {
    auto& dg = gs.player->dodge;
    Vector2 dir = roll_direction(input.get_movement_axis(), gs.player->direction);
    if (!dg.try_start(dir)) return;
    const auto& r = gs.player->entity.rect;
    float cx = r.x + r.width / 2, cy = r.y + r.height / 2;
    g_behavior.on_dodge((float)gs.game_time, gs.current_floor, cx, cy);
    _roll_dust(gs, cx, cy);   // T2 空壳 / T3 实装
}

// B3: 翻滚尘土 — VFXServer 直发原语 → active_effects (2D/3D 双消费, spec §9-1)
void PlayerController::_roll_dust(GameScene& gs, float cx, float cy) {
    VFXServer vfx;
    vfx.ring(cx, cy, 22.0f, {190, 180, 165, 170}, 2, 0.28f);
    vfx.spark_burst(cx, cy, 4, {210, 200, 185, 200}, 0.25f);
    for (auto& e : vfx.effects) gs.active_effects.push_back(e);
}
