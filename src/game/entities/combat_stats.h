#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <functional>

// ============================================================
// CombatStats — 战斗属性组件 (组合模式)
// ============================================================
enum class AttackType { PHYSICAL, MAGICAL, TRUE };

// ============================================================
// BuffInstance — 单个 buff 实例 (挂在 Player / Monster 上)
// ============================================================
struct BuffInstance {
    std::string id;          // "poison" | "slow" | "attack_up"
    int stacks = 1;          // 当前层数 (1 ~ max_stacks)
    float remaining = 0.0f;  // 剩余时间 (秒)
    float tick_timer = 0.0f; // 距下一次 DOT 触发 (仅 poison 等周期 buff 使用)
};

// ============================================================
// Batch 3A: PersistenceScope — 遗物跨层持久化语义
// ============================================================
enum class PersistenceScope : uint8_t {
    FLOOR = 0,  // 当前楼层有效, 换层消失
    RUN = 1,    // 整局有效, 换层保留
};

// ============================================================
// RelicInstance — 局内圣物 (挂在 Player 上)
// ============================================================
struct RelicInstance {
    std::string id;                     // "blood_charm" | "venom_fang" | ...
    PersistenceScope scope = PersistenceScope::FLOOR;
};

struct CombatStats {
    int max_hp;
    int current_hp;
    int attack;
    int physical_defense;
    int magical_defense;
    bool is_alive = true;
    std::unordered_map<std::string, float> modifiers;

    // D3 Step3 E3: 护盾 (SelfHeal Evo3 设置)
    float shield_hp = 0.0f;

    // P2: 玩家受伤减免回调 (由 Player 构造时设置; 怪物默认空). 直接修改传入伤害值.
    std::function<void(int&)> incoming_damage_mod;

    // F10.1: Domain boss invulnerability (set by BossSystemDirector)
    bool domain_invulnerable = false;

    // F10.2: Vulnerable phase damage multiplier (set by BossSystemDirector)
    float vulnerable_dmg_mult = 1.0f;

    // M4a-log: 已记账 HP — 有标签掉血源调用 mark_damage_logged(),
    // 兜底日志据此跳过已上标签的掉血, 避免重复上报
    int logged_hp = -1;
    void mark_damage_logged() { logged_hp = current_hp; }

    // M2-B: 最后受伤来源 (死因归因) — 7 个 [DMG] 打点处赋值;
    // 值语义 string 无悬垂, sim 收尾时读入 RunResult
    std::string last_damage_source;

    CombatStats(int hp = 20, int atk = 5, int pdef = 0, int mdef = 0);

    int take_damage(int amount);
    int heal(int amount);

    int get_effective_attack() const;
    int get_effective_defense(AttackType type = AttackType::PHYSICAL) const;
};
