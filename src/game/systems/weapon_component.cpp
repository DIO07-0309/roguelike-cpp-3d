#include "systems/weapon_component.h"
#include "data/weapon_defs.h"
#include <algorithm>

// ── WeaponRuntime ──

void WeaponRuntime::tick(float dt, float combo_timeout) {
    // Decay combo timer
    if (combo_timer > 0.0f) {
        combo_timer -= dt;
        if (combo_timer <= 0.0f) {
            combo_timer = 0.0f;
            combo_index = 0; // timeout → reset
        }
    }
    // Decay recovery
    if (recovery_timer > 0.0f) {
        recovery_timer -= dt;
        if (recovery_timer <= 0.0f) {
            recovery_timer = 0.0f;
            is_attacking = false;
        }
    }
    // P2-timing: 命中延迟倒计时 (到 0 由 PlayerController 消费结算)
    if (hit_pending && pending_hit_timer > 0.0f) {
        pending_hit_timer -= dt;
        if (pending_hit_timer < 0.0f) pending_hit_timer = 0.0f;
    }
    // Decay fatigue
    if (in_fatigue && fatigue_timer > 0.0f) {
        fatigue_timer -= dt;
        if (fatigue_timer <= 0.0f) {
            fatigue_timer = 0.0f;
            in_fatigue = false;
        }
    }
}

void WeaponRuntime::start_attack(const AttackStageDef& stage, Direction dir) {
    is_attacking = true;
    recovery_timer = stage.recovery;
    recovery_total = stage.recovery;   // P2-timing: 取消窗口基准
    cancel_window = stage.cancel_window;
    hit_pending = true;
    pending_hit_timer = std::max(stage.windup, stage.hit_frame);  // 数据异常时取更晚者
    pending_dir = dir;                // 按下瞬间快照, 命中不再读实时朝向
}

void WeaponRuntime::advance(float combo_timeout) {
    const int max_stages = 3;
    combo_index = (combo_index + 1) % max_stages;
    combo_timer = combo_timeout;
}

void WeaponRuntime::reset_combo() {
    combo_index = 0;
    combo_timer = 0.0f;
}

bool WeaponRuntime::can_act() const { return recovery_cancelable(); }

// P2-timing: 后段可取消判定. cancel_window=0 → 必须等满 recovery.
bool WeaponRuntime::recovery_cancelable() const {
    if (in_fatigue || special.active) return false;
    if (hit_pending) return false;   // P2-timing: 命中未结算不得再出手 (防连点重置)
    if (recovery_timer <= 0.0f) return true;
    return recovery_timer <= recovery_total * cancel_window;
}

// ── WeaponComponent ──

WeaponComponent::WeaponComponent() {
    _def = get_weapon_def("fist_basic");
    _runtime.current_weapon_id = "fist_basic";
}

const WeaponDef* WeaponComponent::_get_or_fist() const {
    if (_def) return _def;
    return get_weapon_def("fist_basic");
}

void WeaponComponent::equip(const std::string& weapon_id) {
    const WeaponDef* wdef = get_weapon_def(weapon_id);
    if (!wdef) return;
    _def = wdef;
    _runtime.current_weapon_id = weapon_id;
    _runtime.reset_combo();
    _runtime.hit_pending = false;  // P2-timing: 换武器清残留
    _runtime.pending_hit_timer = 0.0f;
}

void WeaponComponent::unequip() {
    _def = get_weapon_def("fist_basic");
    _runtime.current_weapon_id = "fist_basic";
    _runtime.reset_combo();
}

WeaponType WeaponComponent::weapon_type() const {
    return _get_or_fist()->type;
}

bool WeaponComponent::can_attack(double game_time) const {
    if (!_runtime.can_act()) return false;
    float cooldown = _runtime.combo_index == 0 ? 0.15f : 0.0f;
    return (game_time - _runtime.last_attack_time) >= cooldown;
}

// P2-timing: 按下启动时序 (伤害在 hit_frame 由 PlayerController 结算).
void WeaponComponent::begin_attack(const AttackStageDef& stage,
                                     double game_time, Direction dir) {
    _runtime.start_attack(stage, dir);
    _runtime.last_attack_time = (float)game_time;
}

// P2-timing: 命中收尾 — 推进连段 + 弩第三段疲劳 (原 execute_attack 后半).
void WeaponComponent::finish_attack(double game_time) {
    const WeaponDef* def = _get_or_fist();
    _runtime.advance(def->combo_timeout);
    _runtime.last_attack_time = (float)game_time;
    if (def->type == WeaponType::CROSSBOW && _runtime.combo_index == 0
        && def->stage_count == 3) {
        _runtime.in_fatigue = true;
        float base_fatigue = 0.5f;
        if (def->affix.type == "cd_reduce")
            base_fatigue *= (1.0f - def->affix.value);
        _runtime.fatigue_timer = base_fatigue;
    }
}

void WeaponComponent::execute_attack(double game_time) {
    const WeaponDef* def = _get_or_fist();
    begin_attack(def->stages[_runtime.combo_index], game_time, Direction::DOWN);
    finish_attack(game_time);
}

void WeaponComponent::tick(float dt) {
    const WeaponDef* def = _get_or_fist();
    _runtime.tick(dt, def->combo_timeout);
}

// ── P2-timing: 待结算命中 ──
bool WeaponComponent::has_pending_hit() const {
    return _runtime.hit_pending && _runtime.pending_hit_timer <= 0.0f;
}

// 一次性消费: 同一帧只允许结算一次 (防双结算).
void WeaponComponent::consume_pending_hit() {
    _runtime.hit_pending = false;
    _runtime.pending_hit_timer = 0.0f;
}

void WeaponComponent::cancel_pending_hit() {
    _runtime.hit_pending = false;
    _runtime.pending_hit_timer = 0.0f;
}

Direction WeaponComponent::pending_hit_dir() const {
    return _runtime.pending_dir;
}

const AttackStageDef& WeaponComponent::current_stage() const {
    const WeaponDef* def = _get_or_fist();
    int idx = std::min(_runtime.combo_index, def->stage_count - 1);
    return def->stages[idx];
}

// ── Backward-compat shims ──

float WeaponComponent::multiplier() const {
    return current_stage().damage_multiplier;
}

bool WeaponComponent::is_heavy() const {
    const WeaponDef* def = _get_or_fist();
    return _runtime.combo_index == 2 && def->stage_count >= 3;
}

void WeaponComponent::hit(double game_time) {
    const WeaponDef* def = _get_or_fist();
    // Advance combo on successful hit
    _runtime.advance(def->combo_timeout);
    _runtime.last_attack_time = (float)game_time;
}

// ── Hit shape queries ──

HitShape WeaponComponent::current_hit_shape() const {
    return current_stage().hit_shape;
}

float WeaponComponent::current_range() const {
    return current_stage().range;
}

float WeaponComponent::current_width() const {
    return current_stage().width;
}

float WeaponComponent::current_shake() const {
    return current_stage().camera_shake;
}

const char* WeaponComponent::current_sfx() const {
    return current_stage().sfx_name.c_str();
}
