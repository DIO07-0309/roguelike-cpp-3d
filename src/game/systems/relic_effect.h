#pragma once
#include <string>

enum class RelicTrigger {
    PASSIVE,
    ON_HIT,
    ON_KILL,
    PRE_DAMAGE,
    ON_HURT,
    ON_FLOOR_ENTER,
    ON_SKILL_CAST,
    ON_DEATH,
};

enum class RelicEffectType {
    MODIFY_STAT,
    ADD_BUFF,
    HEAL,
    DEAL_AOE_DAMAGE,
    DAMAGE_REDUCTION,
    RESET_COOLDOWNS,
    SPAWN_PROJECTILE,
    DEATH_SAVE,       // P2: 致死伤害拦截 (复活/保命)
    ADD_SHIELD,       // P2: 护盾 (吸收伤害)
    DAMAGE_BONUS,     // P2: 出伤加成 (assassin_mark)
    SKILL_POWER,      // P3a: 技能威力
    COOLDOWN_REDUCTION, // P3a: 技能冷却缩减
    COOLDOWN_REFUND,  // P3a: 施放后返还冷却
    FREEZE_EXECUTE,   // P3b: 冻结目标处决
    HP_COST_ADD_DOT,  // P3b: 自损生命换 DOT
    BLEED_SPREAD,     // P3b: 流血传染
    HEAL_IF_BLEED,    // P2b4: 击杀流血目标回血
};

enum class RelicTarget {
    SELF,
    NEAREST_ENEMY,
    ALL_ENEMIES,
};

struct RelicEffectDef {
    RelicTrigger trigger = RelicTrigger::PASSIVE;
    RelicEffectType type = RelicEffectType::MODIFY_STAT;
    RelicTarget target = RelicTarget::SELF;

    std::string stat;
    float value = 0.0f;
    int   value2 = 0;
    std::string buff_id;
    float chance = 1.0f;

    // P2: death_save 专用参数. hp_ratio=0 表示保留 1HP; reduce=受伤减免比例;
    // uses=每局次数(0 表示无限); per_floor=true 则每层重置.
    float hp_ratio = 0.0f;
    float reduce = 0.0f;
    int   uses = 1;
    bool  per_floor = false;
};
