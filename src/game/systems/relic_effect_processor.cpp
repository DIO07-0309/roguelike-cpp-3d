#include "relic_effect_processor.h"
#include "combat_system.h"
#include "combat_stats.h"
#include "player.h"
#include "monster.h"
#include "entities/skill.h"
#include "meta_progression.h"  // P2-meta: 局外冷却缩减
#include <algorithm>
#include <cmath>

// G15: 本文件已删除全部无调用方 API（on_hit/on_pre_damage/on_hurt 实例版、
// static_on_kill、on_relic_acquired/on_relic_removed、tick 空体、
// set_enabled/is_enabled/reset_runtime、_runtime、_passive_applied 及其
// 3 个孤儿私有 helper）。去重：_apply_passive_stat / _remove_passive_stat
// 与 static 版逐字重复，已删；apply-once 不变量下沉到 Player::add_relic。
// 删除后类不再持有状态，_enabled 相关 guard 随之移除（原恒为 true）。

float RelicEffectProcessor::_rng_float() {
    return (float)(rng() % 1000) / 1000.0f;
}

void RelicEffectProcessor::on_kill(
    Player* player, Monster* monster,
    std::vector<Monster*>& all_monsters)
{
    if (!player) return;

    for (auto& relic : player->relics) {
        auto* def = get_relic_def(relic.id);
        if (!def || def->effects.empty()) continue;
        for (auto& eff : def->effects) {
            if (eff.trigger == RelicTrigger::ON_KILL) {
                _apply_on_kill(player, monster, all_monsters, eff);
            }
        }
    }
}

void RelicEffectProcessor::on_floor_enter(Player* player) {
    if (!player) return;

    for (auto& relic : player->relics) {
        auto* def = get_relic_def(relic.id);
        if (!def || def->effects.empty()) continue;
        for (auto& eff : def->effects) {
            if (eff.trigger == RelicTrigger::ON_FLOOR_ENTER) {
                _apply_on_floor_enter(player, eff);
            }
        }
    }
    // PASSIVE stats 不在此重放 —— 由 Player::add_relic 在获得时一次性施加
}

void RelicEffectProcessor::_apply_on_kill(
    Player* player, Monster* monster,
    std::vector<Monster*>& all_monsters,
    const RelicEffectDef& eff)
{
    if (_rng_float() > eff.chance) return;

    if (eff.type == RelicEffectType::DEAL_AOE_DAMAGE) {
        int dmg = static_cast<int>(
            player->combat.get_effective_attack() * eff.value);
        for (auto& m : all_monsters) {
            if (m != monster && m->combat.is_alive) {
                m->combat.take_damage(dmg);
            }
        }
    } else if (eff.type == RelicEffectType::HEAL) {
        int heal = static_cast<int>(
            eff.value * player->combat.max_hp);
        player->combat.heal(heal);
    } else if (eff.type == RelicEffectType::ADD_BUFF) {
        apply_buff(player, eff.buff_id, eff.value2);
    } else if (eff.type == RelicEffectType::HEAL_IF_BLEED) {
        // P2b4: 击杀流血目标回复最大生命比例 (blood_pool).
        bool bleeding = false;
        for (const auto& b : monster->active_buffs)
            if (b.id == "bleed") { bleeding = true; break; }
        if (bleeding) player->combat.heal((int)(player->combat.max_hp * eff.value));
    } else if (eff.type == RelicEffectType::BLEED_SPREAD) {
        // P3b: 击杀流血目标后把流血传给另一个存活敌人 (仅 1 个, 克制).
        for (auto* other : all_monsters) {
            if (other == monster || !other->combat.is_alive) continue;
            apply_buff(other, "bleed", eff.value2);
            break;
        }
    }
}

void RelicEffectProcessor::_apply_on_floor_enter(
    Player* player, const RelicEffectDef& eff)
{
    if (eff.type == RelicEffectType::ADD_BUFF) {
        apply_buff(player, eff.buff_id, eff.value2);
    } else if (eff.type == RelicEffectType::ADD_SHIELD) {
        // P2: value=最大生命比例; 1.0 表示全额 (value2 可作为固定值).
        const float gain = (eff.value > 0.0f)
            ? player->combat.max_hp * eff.value : (float)eff.value2;
        player->combat.shield_hp += gain;
    }
}

// ── Static entry points ──

void RelicEffectProcessor::static_on_hit(Player* player, Monster* target) {
    if (!player || !target) return;
    for (auto& relic : player->relics) {
        auto* def = get_relic_def(relic.id);
        if (!def || def->effects.empty()) continue;
        for (auto& eff : def->effects) {
            if (eff.trigger == RelicTrigger::ON_HIT) {
                if ((float)(rng() % 1000) / 1000.0f > eff.chance) continue;
                if (eff.type == RelicEffectType::ADD_BUFF) {
                    apply_buff(target, eff.buff_id, eff.value2);
                } else if (eff.type == RelicEffectType::FREEZE_EXECUTE) {
                    // P3b: 冻结目标处决 (Boss/精英豁免, 避免跳过整场战斗).
                    if (target->is_boss) continue;
                    bool frozen = false;
                    for (const auto& b : target->active_buffs)
                        if (b.id == "freeze") { frozen = true; break; }
                    if (frozen) target->combat.take_damage(target->combat.current_hp);
                } else if (eff.type == RelicEffectType::HP_COST_ADD_DOT) {
                    // P3b: 自损当前生命换 DOT (文案已同步为消耗 X% 当前生命).
                    if (player->combat.current_hp <= 1) continue;
                    player->combat.take_damage(
                        std::max(1, (int)(player->combat.current_hp * eff.value)));
                    apply_buff(target, eff.buff_id, eff.value2);
                }
            }
        }
    }
}

void RelicEffectProcessor::static_on_pre_damage(
    DamageContext& ctx, Player* player)
{
    if (!player) return;
    for (auto& relic : player->relics) {
        auto* def = get_relic_def(relic.id);
        if (!def || def->effects.empty()) continue;
        for (auto& eff : def->effects) {
            if (eff.trigger == RelicTrigger::PRE_DAMAGE &&
                eff.type == RelicEffectType::DAMAGE_BONUS) {
                // P2: 出伤加成 (assassin_mark); buff_id 非空时要求玩家持有该 buff.
                if (!eff.buff_id.empty()) {
                    bool held = false;
                    for (const auto& b : player->active_buffs)
                        if (b.id == eff.buff_id) { held = true; break; }
                    if (!held) continue;
                }
                if ((float)(rng() % 1000) / 1000.0f < eff.chance) {
                    ctx.final_damage = static_cast<int>(
                        ctx.final_damage * (1.0f + eff.value));
                }
            }
        }
    }
}

// P3a: 技能施放 — 按当前圣物重算加成, 并处理施放后冷却返还.
void RelicEffectProcessor::on_skill_cast(
    Player* player, Skill* skill, double game_time) {
    if (!player || !skill) return;
    float cd_bonus = 0.0f, power_bonus = 0.0f;
    for (auto& relic : player->relics) {
        auto* def = get_relic_def(relic.id);
        if (!def || def->effects.empty()) continue;
        for (auto& eff : def->effects) {
            if (eff.trigger == RelicTrigger::PASSIVE) {
                if (eff.stat == "cooldown_reduction") cd_bonus += eff.value;
                else if (eff.stat == "skill_power") power_bonus += eff.value;
            }
            if (eff.trigger == RelicTrigger::ON_SKILL_CAST &&
                eff.type == RelicEffectType::COOLDOWN_REFUND &&
                ((float)(rng() % 1000) / 1000.0f) <= eff.chance) {
                if (eff.buff_id == "all_cooling") {
                    for (auto& s : player->skills.active_skills)
                        if (s->remaining_cooldown(game_time) > 0.0f)
                            s->refund_cooldown(eff.value);
                } else {
                    skill->refund_cooldown(eff.value);
                }
            }
        }
    }
    // P2-meta: 局外冷却缩减 (permanent_bonus 为负值, 转为正 cd_bonus)
    cd_bonus += -meta_bonus_for(player, "skill_cd");
    skill->set_relic_bonus(cd_bonus, power_bonus);
}

// P2: 玩家受伤减免 + 低血触发 (CombatStats 回调, 所有 take_damage 自动经过).
void RelicEffectProcessor::static_on_incoming_damage(Player* player, int& amount) {
    if (!player || amount <= 0) return;
    // P2: 暗影面纱自带 20% 减伤 (night_veil / shadow_cloak 共用此 buff).
    for (const auto& b : player->active_buffs)
        if (b.id == "shadow_veil") { amount = (int)(amount * 0.80f); break; }
    for (auto& relic : player->relics) {
        auto* def = get_relic_def(relic.id);
        if (!def || def->effects.empty()) continue;
        for (auto& eff : def->effects) {
            if (eff.trigger == RelicTrigger::PRE_DAMAGE &&
                eff.type == RelicEffectType::DAMAGE_REDUCTION) {
                if ((float)(rng() % 1000) / 1000.0f < eff.chance)
                    amount = (int)(amount * (1.0f - eff.value));
            } else if (eff.trigger == RelicTrigger::ON_HURT &&
                       eff.type == RelicEffectType::ADD_BUFF) {
                // 低血阈值 (value=0.30) 且未持有该 buff 时施加一次.
                if (player->combat.max_hp <= 0 ||
                    (float)player->combat.current_hp / player->combat.max_hp > eff.value)
                    continue;
                bool held = false;
                for (const auto& b : player->active_buffs)
                    if (b.id == eff.buff_id) { held = true; break; }
                if (!held) apply_buff(player, eff.buff_id, eff.value2);
            }
        }
    }
}

// PASSIVE apply/remove — 调用点: Player::add_relic / remove_relic, RewardManager
void RelicEffectProcessor::apply_passive_for_relic(
    Player* player, const std::string& relic_id)
{
    if (!player || relic_id.empty()) return;
    auto* def = get_relic_def(relic_id);
    if (!def || def->effects.empty()) return;
    for (auto& eff : def->effects) {
        if (eff.trigger == RelicTrigger::PASSIVE) {
            if (eff.stat == "physical_defense")
                player->combat.physical_defense += static_cast<int>(eff.value);
            else if (eff.stat == "magical_defense")
                player->combat.magical_defense += static_cast<int>(eff.value);
            else if (eff.stat == "max_hp") {
                player->combat.max_hp += static_cast<int>(eff.value);
                player->combat.current_hp += static_cast<int>(eff.value);
            } else if (!eff.stat.empty()) {
                // P3b: 未知 stat 作为通用属性修正 (各计算点按 key 消费).
                player->combat.modifiers[eff.stat] += eff.value;
            }
        }
    }
}

void RelicEffectProcessor::remove_passive_for_relic(
    Player* player, const std::string& relic_id)
{
    if (!player || relic_id.empty()) return;
    auto* def = get_relic_def(relic_id);
    if (!def || def->effects.empty()) return;
    for (auto& eff : def->effects) {
        if (eff.trigger == RelicTrigger::PASSIVE) {
            if (eff.stat == "physical_defense")
                player->combat.physical_defense -= static_cast<int>(eff.value);
            else if (eff.stat == "magical_defense")
                player->combat.magical_defense -= static_cast<int>(eff.value);
            else if (eff.stat == "max_hp") {
                player->combat.max_hp -= static_cast<int>(eff.value);
                player->combat.current_hp = std::min(
                    player->combat.current_hp, player->combat.max_hp);
            } else if (!eff.stat.empty()) {
                player->combat.modifiers[eff.stat] -= eff.value;  // P3b
            }
        }
    }
}
