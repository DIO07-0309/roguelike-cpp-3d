#include "game_scene_combat.h"
#include "game_scene.h"
#include "event_bus.h"
#include "combat_system.h"
#include "growth_curve.h"
#include "core/sim/sim_redesign_flags.h"  // P3-redesign: sim 数值调整开关
#include "core/sim/sim_tuning.h"          // P3-redesign: 系统性调参旋钮
#include "relic_progression.h"
#include "systems/first_hint.h"   // P0: 首次获得圣物提示
#include "floor_manager.h"
#include "scene_tree.h"
#include "core/logger.h"
#include "audio_server.h"
#include "boss_system_director.h"
#include "gameplay_system_director.h"
#include "presentation_system_director.h"
#include "build_score.h"
#include "meta_progression.h"  // P2-meta: 局外经验加成
#include "boss_narrative.h"
#include "world_state.h"
#include "relationship_system.h"
#include "combat_feel.h"
#include "config.h"
#include "skill.h"
#include <cstdio>
#include <algorithm>

// ============================================================
// GameSceneCombat — 战斗善后
// ============================================================
void GameSceneCombat::applyKillFeedback(Monster* m) {
    EventBus::inst().emit(m->is_boss ? GameEventType::BOSS_DEAD
                                      : GameEventType::MONSTER_DIED,
                           m, _s.current_floor, 0.0f, m->name.c_str());
    if (!_s._sim_mode && _s._camera_def_loaded) {
        float stun_duration = _s._camera_director.fov_scale() > 0.9f ? 0.08f : 0.12f;
        _s._hit_stop.trigger(stun_duration);
        _s._camera_director.trigger_kill_stun();
        float shake = m->is_boss ? 16.0f : (m->is_elite ? 8.0f : 4.0f);
        _s._presentation.trigger_shake(shake);
        if (m->is_boss) _s._camera_director.exit_boss_war();
    }
    if (!_s._sim_mode && _s.get_tree()) {
        const char* death_sfx = m->is_boss ? "bolt" : (m->is_elite ? "slash" : "hit");
        _s.get_tree()->get_audio()->play_sfx(death_sfx, m->is_boss ? 0.7f : 0.5f);
    }
    _s._gameplay.run_stats.total_kills++;
    if (m->is_boss) _s._gameplay.run_stats.bosses_killed++;
    if (m->is_elite) _s._gameplay.run_stats.elite_kills++;
}

void GameSceneCombat::grantKillXp(Monster* m) {
    int xp = m->is_boss ? (int)(XP_PER_KILL_BOSS * g_growth.exp_scale(_s.current_floor))
                        : (int)((XP_PER_KILL_BASE + (int)(m->combat.max_hp * 0.5f))
                                * g_growth.exp_scale(_s.current_floor));
    if (m->is_elite && !m->is_boss) xp = xp * 3 / 2;
    // P2-meta: 局外「经验」天赋 (run 快照; sim 恒 0) — 四舍五入避免小经验被截断
    xp = (int)(xp * (1.0f + meta_bonus_for(_s.player.get(), "exp_bonus")) + 0.5f);
    _s.player->xp += xp;
    bool leveled = false;
    while (_s.player->xp >= _s.player->xp_to_next) {
        _s.player->level++;
        leveled = true;
        _s.player->xp -= _s.player->xp_to_next;
        _s.player->xp_to_next = Player::calc_xp_for_level(_s.player->level + 1);
        // P3-redesign: sim 数值调整 (真实游戏不变)
        const bool sim_numeric = sim_redesign_active() && sim_redesign_flags().numeric;
        _s.player->combat.attack += sim_numeric ? sim_tuning::player_atk_per_level() : 2;
        _s.player->combat.physical_defense += sim_numeric ? 2 : 1;
        _s.player->combat.magical_defense += sim_numeric ? 2 : 1;
        _s.player->combat.max_hp += sim_numeric ? sim_tuning::player_hp_per_level() : 10;
        _s.player->combat.current_hp = get_effective_max_hp(_s.player.get());
        _s.get_tree()->get_audio()->play_sfx("levelup");
        _s._presentation.trigger_shake(CombatFeelSystem::SHAKE_LIGHT);
        _s._presentation.trigger_freeze(CombatFeelSystem::HEAVY_HIT);
        char lv_buf[64];
        snprintf(lv_buf, sizeof(lv_buf), "升级了! Lv%d", _s.player->level);
        _s._presentation.show_message(lv_buf, 1.8f);
        LOG_INFO("玩家升级! Lv%d HP:%d ATK:%d", _s.player->level,
            _s.player->combat.max_hp, _s.player->combat.get_effective_attack());
        if (_s.player->skills.can_learn()) {
            auto names = get_learned_names(_s.player->skills);
            auto sk = random_active_skill(names, true);
            _s.player->skills.learn(std::move(sk));
            _s.player->skills.apply_all_passives(_s.player.get());
        }
        _s.on_player_leveled.emit(_s.player->level);
    }
    if (leveled) EventBus::inst().emit(GameEventType::PLAYER_LEVEL_UP,
                                        _s.player.get(), _s.player->level);
}

// ── G53: applyBossReward 拆出的三段 ─────────────────────────

// 击杀播报 + 世界 flag / 关系奖励 (F5/F10/F15 三个节点各自的副作用)
void GameSceneCombat::_apply_boss_kill_flags() {
    if (_s.current_floor == 5) {
        _s._gameplay.world_state.set(WorldFlag::Boss1_Defeated);
        _s._gameplay.story.boss_dead(5);
        for (auto& r : _s._gameplay.rels.all()) _s._gameplay.rels.add_respect(r.npc_id, 1);
    }
    if (_s.current_floor == 10) {
        _s._gameplay.world_state.set(WorldFlag::Boss2_Defeated);
        _s._gameplay.story.boss_dead(10);
        for (auto& r : _s._gameplay.rels.all()) _s._gameplay.rels.add_respect(r.npc_id, 1);
    }
    if (_s.current_floor == 15) {
        _s._gameplay.world_state.set(WorldFlag::Boss3_Defeated);
        if (_s._gameplay.world_state.has(WorldFlag::Boss1_Defeated)
            && _s._gameplay.world_state.has(WorldFlag::Boss2_Defeated))
            _s._gameplay.world_state.set(WorldFlag::All_Boss_Defeated);
        _s._gameplay.story.boss_dead(15);
        for (auto& r : _s._gameplay.rels.all()) _s._gameplay.rels.add_respect(r.npc_id, 2);
    }
    // 完美结局前置: 三个 Boss 全清 + 未走黑暗路线 + 神官信任≥3
    if (_s._gameplay.world_state.has(WorldFlag::All_Boss_Defeated)
        && !_s._gameplay.world_state.has(WorldFlag::Accepted_Curse)
        && !_s._gameplay.world_state.has(WorldFlag::Blood_Ritual)
        && !_s._gameplay.world_state.has(WorldFlag::Merchant_Killed)
        && _s._gameplay.world_state.counter("priest_trust") >= 3)
        _s._gameplay.world_state.set(WorldFlag::True_Ending_Ready);
}

// 击杀反馈: 播报/音效/屏震/冻结 + 遗言
void GameSceneCombat::_play_boss_death_feedback(Monster* m) {
    LOG_INFO("Boss击杀! %s - 第%d层", m->name.c_str(), _s.current_floor);
    _s._boss.notify_death(_s._gameplay.world_state, _s._gameplay.rels, _s._gameplay.quest_mgr);
    _s.get_tree()->get_audio()->play_sfx("victory");
    _s._presentation.trigger_shake(CombatFeelSystem::SHAKE_BOSS);
    _s._presentation.trigger_freeze(CombatFeelSystem::BOSS_HIT);
    BuildType bt = calculate_build(_s.player.get()).identify();
    const BossDialogue* dd = _s._boss.narrative.find_death(
        _s.current_floor, _s._gameplay.world_state, bt);
    if (dd && dd->death) {
        _s._presentation.room_msg = dd->death;
        _s._presentation.room_msg_timer = 3.0f;
    }
}

// 掉落 + 治疗 + 随机遗物 + 额外物品
void GameSceneCombat::_grant_boss_drops(Monster* m) {
    _s._drop_boss_reward(m);
    int heal_amt = (int)(get_effective_max_hp(_s.player.get()) * 0.30f);
    heal_player(_s.player.get(), heal_amt);
    auto all_ids = get_all_relic_ids();
    std::vector<std::string> candidates;
    for (auto& id : all_ids)
        if (!player_has_relic(_s.player.get(), id))
            candidates.push_back(id);
    if (!candidates.empty()) {
        std::string chosen = candidates[rng() % candidates.size()];
        _s.player->add_relic(chosen, PersistenceScope::RUN);
        const RelicDef* def = get_relic_def(chosen);
        if (def) {
            _s._presentation.room_msg = "RELIC:" + def->name;
            g_relic_archive.mark_obtained(chosen, rarity_level(def->rarity));
            first_hint(_s, "relic_first", "圣物已加入收藏", "按 R 查看效果与收集进度");
            EventBus::inst().emit(GameEventType::RELIC_GAIN, _s.player.get(),
                                  rarity_level(def->rarity), 0.0f, chosen.c_str());
        }
        _s._presentation.room_msg_timer = 3.5f;
    }
    auto extra_item = generate_random_item();
    if (extra_item) {
        auto [btx, bty] = _s.game_map->pixel_to_tile(m->entity.position.x, m->entity.position.y);
        auto [dx, dy] = _s.game_map->nearest_walkable(btx + 3, bty);   // A15-fix3: 不落墙里
        _s.ground_items.push_back({extra_item, dx, dy});
    }
}

void GameSceneCombat::applyBossReward(Monster* m) {
    if (!(m->is_boss && is_boss_floor(_s.current_floor))) return;
    _play_boss_death_feedback(m);
    _apply_boss_kill_flags();
    _grant_boss_drops(m);
}

void GameSceneCombat::applyNormalLoot(Monster* m) {
    if (!m) return;
    float drop_chance = m->is_elite ? LOOT_DROP_CHANCE * 1.5f : LOOT_DROP_CHANCE;
    drop_chance *= g_growth.gold_scale(_s.current_floor);
    if ((float)(rng() % 1000) / 1000.0f < drop_chance) {
    auto [tx, ty] = _s.game_map->pixel_to_tile(m->entity.position.x, m->entity.position.y);
    if (auto loot = generate_random_item()) _s.ground_items.push_back({loot, tx, ty});
    }
}

void GameSceneCombat::applyKillRelics(Monster* m) {
    if (!_s.player) return;
    if (player_has_relic(_s.player.get(), "leech_blade")) {
        const RelicDef* def = get_relic_def("leech_blade");
        float chance = def ? def->param : 0.20f;
        int heal = def ? def->param2 : 5;
        if ((rng() % 1000) < (int)(chance * 1000.0f))
            heal_player(_s.player.get(), heal);
    }
    if (player_has_relic(_s.player.get(), "battle_totem")) {
        if ((rng() % 1000) < (int)(0.15f * 1000.0f))
            apply_buff(_s.player.get(), "attack_up", 1);
    }
    if (player_has_relic(_s.player.get(), "battle_medal"))
        heal_player(_s.player.get(), 3);
    if (player_has_relic(_s.player.get(), "vampire_fang")) {
        int vheal = (int)(get_effective_max_hp(_s.player.get()) * 0.08f);
        if (vheal > 0) heal_player(_s.player.get(), vheal);
    }
    if (player_has_relic(_s.player.get(), "thunder_core") && (rng() % 100) < 30) {
        float px = _s.player->entity.rect.x + _s.player->entity.rect.width / 2;
        float py = _s.player->entity.rect.y + _s.player->entity.rect.height / 2;
        int tdmg = (int)(get_effective_attack(_s.player.get()) * 1.5f);
        for (auto& om : _s.monsters) {
            if (!om->combat.is_alive) continue;
            float d = hypotf(om->entity.rect.x + om->entity.rect.width / 2 - px,
                             om->entity.rect.y + om->entity.rect.height / 2 - py);
            if (d < 4.0f * 32.0f)
                om->combat.take_damage(tdmg);
        }
        LOG_INFO("[RELIC] 雷霆核心触发AOE: %d伤害", tdmg);
    }
    if (player_has_relic(_s.player.get(), "time_fragment") && (rng() % 100) < 5) {
        for (auto& sk : _s.player->skills.active_skills)
            sk->reset_cooldown();
        LOG_INFO("[RELIC] 时之碎片重置所有技能冷却");
    }
}

void GameSceneCombat::applyNewRelicEffects(Monster* m) {
    if (!_s.player || !m) return;
    std::vector<Monster*> raw;
    for (auto& om : _s.monsters) raw.push_back(om.get());
    _relic_fx.on_kill(_s.player.get(), m, raw);
}

void GameSceneCombat::refreshStairsIfCleared() {
    if (FloorManager::is_floor_cleared(_s.monsters) && !_s.stairs_active)
        _s._activate_stairs();
}

void GameSceneCombat::on_monster_killed(Monster* m) {
    if (!m || m->kill_processed) return;
    m->kill_processed = true;
    applyKillFeedback(m);
    grantKillXp(m);
    if (m->is_boss && is_boss_floor(_s.current_floor)) {
        applyBossReward(m);
    } else {
        applyNormalLoot(m);
    }
    refreshStairsIfCleared();
    applyKillRelics(m);
    applyNewRelicEffects(m);
}

void GameSceneCombat::cleanup_dead_monsters() {
    auto it = _s.monsters.begin();
    while (it != _s.monsters.end()) {
        if (!(*it)->combat.is_alive) {
            on_monster_killed(it->get());
            it = _s.monsters.erase(it);
        } else ++it;
    }
    if (FloorManager::is_floor_cleared(_s.monsters) && !_s.stairs_active)
        _s._activate_stairs();
}

void GameSceneCombat::apply_pending_damage() {
    // P1-C4-fix(UAF): 挂起伤害按 instance_id 查找目标 — 原裸 Monster* 在
    // 时停中可被 cleanup 释放 (Q3.5 修复的遗留缺口: 指针失效只靠 valid 检查
    // 兜底, 但堆地址复用会欺骗检查 / 常规失效直接丢伤害 → 同 seed 双结局).
    for (auto& [target_id, dmg] : _s.pending_damage) {
        for (auto& mm : _s.monsters) {
            if (mm->instance_id == target_id && mm->combat.is_alive) {
                mm->combat.take_damage(dmg);
                break;
            }
        }
    }
    auto it = _s.monsters.begin();
    while (it != _s.monsters.end()) {
        if (!(*it)->combat.is_alive) {
            on_monster_killed(it->get());
            it = _s.monsters.erase(it);
        } else ++it;
    }
    _s.pending_damage.clear();
}
