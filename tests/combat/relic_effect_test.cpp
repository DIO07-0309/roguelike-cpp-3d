// G14: 圣物效果真实测试 — 替换假测试。
// 旧版在文件内重新定义了 RelicTrigger / RelicEffectType / RelicTarget / DamageType
// 四个枚举 + RelicEffectDef / RelicEffectRuntime / DamageContext 三个结构体,
// 203 行全部测自己的副本, 生产代码改了照样全绿。
// 本文件直连 RelicEffectProcessor + load_relic_defs, 数值取自 resources/relics.json。
//
// G15: 只测活路径。G14 版有 2 个用例调 on_relic_acquired / on_relic_removed ——
// 那对方法**生产代码从未调用**(apply-once 表 _passive_applied 从未接线),
// 测的是死代码。现改为测 Player::add_relic / remove_relic, 它们才是生产入口。
// 顺带修掉两个真实缺陷: add_relic 无防重(重复获得二次叠加被动),
// remove_relic 无幂等(重复移除过度扣减)。
#include <gtest/gtest.h>

#include "systems/relic_effect_processor.h"
#include "systems/combat_system.h"
#include "entities/player.h"
#include "entities/monster.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

TEST(RelicEffect, DeathSaveDataIsHonestAndParsed) {
    ASSERT_TRUE(load_relic_defs("resources/relics.json"));
    const char* ids[] = {"phoenix_rebirth", "god_hand",
                         "phoenix_feather", "unyielding"};
    for (const char* id : ids) {
        const RelicDef* def = get_relic_def(id);
        ASSERT_NE(def, nullptr) << id;
        bool has_save = false;
        for (const auto& eff : def->effects) {
            if (eff.trigger == RelicTrigger::ON_DEATH &&
                eff.type == RelicEffectType::DEATH_SAVE) {
                has_save = true;
                EXPECT_GT(eff.uses, 0) << id << " 无使用次数";
            }
        }
        EXPECT_TRUE(has_save) << id << " 缺少 death_save 执行路径";
        EXPECT_EQ(def->desc.find("满血"), std::string::npos) << id << " 文案仍过度承诺";
        EXPECT_EQ(def->desc.find("3秒无敌"), std::string::npos) << id << " 文案仍过度承诺";
    }
}

TEST(RelicEffect, Batch2ShieldVeilAndReductionData) {
    ASSERT_TRUE(load_relic_defs("resources/relics.json"));
    struct Expect { const char* id; RelicTrigger trigger; RelicEffectType type; };
    const Expect table[] = {
        {"bastion_shield", RelicTrigger::ON_FLOOR_ENTER, RelicEffectType::ADD_SHIELD},
        {"tiny_shield",    RelicTrigger::PRE_DAMAGE,      RelicEffectType::DAMAGE_REDUCTION},
        {"assassin_mark",  RelicTrigger::PRE_DAMAGE,      RelicEffectType::DAMAGE_BONUS},
        {"night_veil",     RelicTrigger::ON_HURT,         RelicEffectType::ADD_BUFF},
        {"shadow_cloak",   RelicTrigger::ON_FLOOR_ENTER,  RelicEffectType::ADD_BUFF},
        {"soul_lantern",   RelicTrigger::ON_FLOOR_ENTER,  RelicEffectType::ADD_SHIELD},
    };
    for (const auto& e : table) {
        const RelicDef* def = get_relic_def(e.id);
        ASSERT_NE(def, nullptr) << e.id;
        bool found = false;
        for (const auto& eff : def->effects)
            if (eff.trigger == e.trigger && eff.type == e.type) found = true;
        EXPECT_TRUE(found) << e.id << " 缺少预期执行路径";
    }
}

TEST(RelicEffect, Batch3aSkillAndCooldownData) {
    ASSERT_TRUE(load_relic_defs("resources/relics.json"));
    struct Expect { const char* id; const char* stat; RelicTrigger trigger;
                    RelicEffectType type; };
    const Expect table[] = {
        {"infinity_orb",  "skill_power",        RelicTrigger::PASSIVE,      RelicEffectType::MODIFY_STAT},
        {"magic_quill",   "cooldown_reduction", RelicTrigger::PASSIVE,      RelicEffectType::MODIFY_STAT},
        {"chrono_stone",  "cooldown_reduction", RelicTrigger::PASSIVE,      RelicEffectType::MODIFY_STAT},
        {"chaos_dice",    "",                   RelicTrigger::ON_SKILL_CAST, RelicEffectType::COOLDOWN_REFUND},
        {"paradox_orb",   "all_cooling",        RelicTrigger::ON_SKILL_CAST, RelicEffectType::COOLDOWN_REFUND},
    };
    for (const auto& e : table) {
        const RelicDef* def = get_relic_def(e.id);
        ASSERT_NE(def, nullptr) << e.id;
        bool found = false;
        for (const auto& eff : def->effects) {
            if (eff.trigger != e.trigger || eff.type != e.type) continue;
            if (e.stat[0] && eff.stat != e.stat && eff.buff_id != e.stat) continue;
            found = true;
        }
        EXPECT_TRUE(found) << e.id << " 缺少预期执行路径";
    }
    // 技能等级+1 的过度承诺必须已从文案消失.
    const RelicDef* orb = get_relic_def("infinity_orb");
    ASSERT_NE(orb, nullptr);
    EXPECT_EQ(orb->desc.find("技能等级"), std::string::npos);
}

TEST(RelicEffect, Batch3bElementData) {
    ASSERT_TRUE(load_relic_defs("resources/relics.json"));
    struct Expect { const char* id; RelicTrigger trigger; RelicEffectType type; };
    const Expect table[] = {
        {"absolute_zero",     RelicTrigger::ON_HIT,   RelicEffectType::FREEZE_EXECUTE},
        {"winter_crown",      RelicTrigger::ON_HIT,   RelicEffectType::ADD_BUFF},
        {"glacier_shard",     RelicTrigger::PASSIVE,  RelicEffectType::MODIFY_STAT},
        {"frozen_crystal",    RelicTrigger::ON_HIT,   RelicEffectType::ADD_BUFF},
        {"storm_caller",      RelicTrigger::ON_HIT,   RelicEffectType::ADD_BUFF},
        {"lightning_rod",     RelicTrigger::ON_HIT,   RelicEffectType::ADD_BUFF},
        {"divine_storm",      RelicTrigger::ON_HIT,   RelicEffectType::ADD_BUFF},
        {"crimson_blade",     RelicTrigger::PASSIVE,  RelicEffectType::MODIFY_STAT},
        {"sacrificial_dagger",RelicTrigger::ON_HIT,   RelicEffectType::HP_COST_ADD_DOT},
        {"hemoplague",        RelicTrigger::ON_KILL,  RelicEffectType::BLEED_SPREAD},
        {"ignition_ring",     RelicTrigger::ON_HIT,   RelicEffectType::ADD_BUFF},
        {"inferno_core",      RelicTrigger::ON_KILL,  RelicEffectType::DEAL_AOE_DAMAGE},
        {"venom_vein",        RelicTrigger::PASSIVE,  RelicEffectType::MODIFY_STAT},
        {"plague_heart",      RelicTrigger::ON_FLOOR_ENTER, RelicEffectType::ADD_BUFF},
    };
    for (const auto& e : table) {
        const RelicDef* def = get_relic_def(e.id);
        ASSERT_NE(def, nullptr) << e.id;
        bool found = false;
        for (const auto& eff : def->effects)
            if (eff.trigger == e.trigger && eff.type == e.type) found = true;
        EXPECT_TRUE(found) << e.id << " 缺少预期执行路径";
    }
    // 过度承诺文案必须消失.
    const RelicDef* az = get_relic_def("absolute_zero");
    ASSERT_NE(az, nullptr);
    EXPECT_EQ(az->desc.find("秒杀"), std::string::npos);
}

TEST(RelicEffect, Batch4SummonAndHalfFixedData) {
    ASSERT_TRUE(load_relic_defs("resources/relics.json"));
    struct Expect { const char* id; const char* stat; RelicTrigger trigger;
                    RelicEffectType type; };
    const Expect table[] = {
        {"necromancer_tome", "summon_attack_pct", RelicTrigger::PASSIVE, RelicEffectType::MODIFY_STAT},
        {"soul_chain",       "summon_attack_pct", RelicTrigger::PASSIVE, RelicEffectType::MODIFY_STAT},
        {"swarm_queen",      "summon_count",      RelicTrigger::PASSIVE, RelicEffectType::MODIFY_STAT},
        {"spirit_army",      "summon_count",      RelicTrigger::PASSIVE, RelicEffectType::MODIFY_STAT},
        {"dragon_heart",     "physical_defense",  RelicTrigger::PASSIVE, RelicEffectType::MODIFY_STAT},
        {"blood_pool",       "",                  RelicTrigger::ON_KILL, RelicEffectType::HEAL_IF_BLEED},
        {"frozen_heart",     "frostbite",         RelicTrigger::ON_HIT,  RelicEffectType::ADD_BUFF},
    };
    for (const auto& e : table) {
        const RelicDef* def = get_relic_def(e.id);
        ASSERT_NE(def, nullptr) << e.id;
        bool found = false;
        for (const auto& eff : def->effects) {
            if (eff.trigger != e.trigger || eff.type != e.type) continue;
            if (e.stat[0] && eff.stat != e.stat && eff.buff_id != e.stat) continue;
            found = true;
        }
        EXPECT_TRUE(found) << e.id << " 缺少预期执行路径";
    }
}

// main.cpp 中的字体全局在测试中桩化 (与 floor_lifecycle_test.cpp 一致)
Font g_font = {0};
Font g_font_small = {0};
bool g_font_loaded = false;

namespace {

void load_defs() {
    load_buff_defs("resources/buffs.json");
    load_relic_defs("resources/relics.json");
}

std::unique_ptr<Player> make_player(int hp = 100, int atk = 10, int pdef = 0) {
    auto p = std::make_unique<Player>(0, 0, 200, hp, atk, pdef, 0);
    p->combat.max_hp = hp;
    p->combat.current_hp = hp;
    p->combat.physical_defense = pdef;
    return p;
}

std::unique_ptr<Monster> make_monster(int hp) {
    auto m = std::make_unique<Monster>(0, 0, "测试怪", hp, 5, 0, 0, RED);
    m->combat.current_hp = hp;
    m->combat.is_alive = true;
    return m;
}

int stacks_of(const Player* p, const char* id) {
    for (const auto& b : p->active_buffs)
        if (b.id == id) return b.stacks;
    return 0;
}

}  // namespace

// ── 契约 1: JSON 装载真实效果定义 ─────────────────────────────
// iron_ring: passive / modify_stat / physical_defense +5
TEST(RelicEffect, LoadsRealRelicEffectDefs) {
    load_defs();
    const RelicDef* ring = get_relic_def("iron_ring");
    ASSERT_NE(ring, nullptr);
    ASSERT_EQ(ring->effects.size(), 1u);
    EXPECT_EQ(ring->effects[0].trigger, RelicTrigger::PASSIVE);
    EXPECT_EQ(ring->effects[0].type, RelicEffectType::MODIFY_STAT);
    EXPECT_EQ(ring->effects[0].stat, "physical_defense");
    EXPECT_FLOAT_EQ(ring->effects[0].value, 5.0f);
}

// ── 契约 2: 静态被动 apply/remove 严格对称 ────────────────────
TEST(RelicEffect, StaticPassiveApplyAndRemoveAreSymmetric) {
    load_defs();
    auto p = make_player();
    const int base = p->combat.physical_defense;

    RelicEffectProcessor::apply_passive_for_relic(p.get(), "iron_ring");
    EXPECT_EQ(p->combat.physical_defense, base + 5);

    RelicEffectProcessor::remove_passive_for_relic(p.get(), "iron_ring");
    EXPECT_EQ(p->combat.physical_defense, base);
}

// ── 契约 3: 移除未持有的圣物必须无效 (防防御变负) ─────────────
// remove_passive_for_relic 是纯逆运算, 无幂等保护 —— 守卫在 Player::remove_relic。
TEST(RelicEffect, RemoveRelicWithoutAcquireIsNoOp) {
    load_defs();
    auto p = make_player(100, 10, 2);

    p->remove_relic("iron_ring");

    EXPECT_EQ(p->combat.physical_defense, 2)
        << "从未持有过的圣物不得被扣减被动";
    EXPECT_TRUE(p->relics.empty());
}

// ── 契约 4: 重复 remove_relic 只回滚一次 ──────────────────────
TEST(RelicEffect, RemoveRollsBackExactlyOnce) {
    load_defs();
    auto p = make_player(100, 10, 2);

    p->add_relic("iron_ring", PersistenceScope::RUN);
    EXPECT_EQ(p->combat.physical_defense, 7);

    p->remove_relic("iron_ring");
    EXPECT_EQ(p->combat.physical_defense, 2);

    p->remove_relic("iron_ring");   // 第二次应无操作
    EXPECT_EQ(p->combat.physical_defense, 2)
        << "重复 remove 不得把物防扣成负数";
}

// ── 契约 5: 重复获得同名圣物, 被动 stat 只叠加一次 ────────────
// apply-once 不变量在 Player::add_relic (原 RelicEffectProcessor::_passive_applied
// 从未接线, 重复获得会二次叠加 —— G15 删表并下沉不变量到此)。
TEST(RelicEffect, AddRelicAppliesPassiveOnlyOnce) {
    load_defs();
    auto p = make_player(100, 10, 2);

    p->add_relic("iron_ring", PersistenceScope::RUN);
    EXPECT_EQ(p->combat.physical_defense, 7);
    EXPECT_EQ(p->relics.size(), 1u);

    p->add_relic("iron_ring", PersistenceScope::RUN);
    EXPECT_EQ(p->combat.physical_defense, 7)
        << "重复获得不得二次叠加被动 stat";
    EXPECT_EQ(p->relics.size(), 1u);
}

// ── 契约 6: 未知圣物 id 静默忽略 ──────────────────────────────
TEST(RelicEffect, UnknownRelicIdIsIgnored) {
    load_defs();
    auto p = make_player(100, 10, 2);

    RelicEffectProcessor::apply_passive_for_relic(p.get(), "no_such_relic");
    RelicEffectProcessor::remove_passive_for_relic(p.get(), "");

    EXPECT_EQ(p->combat.physical_defense, 2);
}

// ── 契约 7: emerald_heart 进入新层施加 regen 3 层 ────────────
TEST(RelicEffect, EmeraldHeartAppliesRegenOnFloorEnter) {
    load_defs();
    RelicEffectProcessor proc;
    auto p = make_player();
    p->add_relic("emerald_heart", PersistenceScope::RUN);

    proc.on_floor_enter(p.get());

    EXPECT_EQ(stacks_of(p.get(), "regen"), 3);
}

// ── 契约 8: thunder_orb 击杀 AOE 只伤旁观者, 绝不误伤被击杀者 ─
// 30% 概率触发, 跑 300 次确保至少命中一次; 每次伤害 = 有效攻击 × 1.0 = 10。
TEST(RelicEffect, OnKillAoEHitsBystandersNeverTheVictim) {
    load_defs();
    RelicEffectProcessor proc;
    auto player = make_player(/*atk=*/10);
    player->add_relic("thunder_orb", PersistenceScope::RUN);

    int total_bystander_damage = 0;
    for (int i = 0; i < 300; ++i) {
        auto victim = make_monster(100000);
        auto bystander = make_monster(100000);
        std::vector<Monster*> all{victim.get(), bystander.get()};

        proc.on_kill(player.get(), victim.get(), all);

        EXPECT_EQ(victim->combat.current_hp, 100000)
            << "被击杀者不得被自家 AOE 打中 (iter " << i << ")";
        total_bystander_damage += 100000 - bystander->combat.current_hp;
    }

    EXPECT_GT(total_bystander_damage, 0)
        << "300 次 × 30% 概率下旁观者从未受伤 — AOE 未生效";
    EXPECT_EQ(total_bystander_damage % 10, 0)
        << "单次 AOE 伤害应为 有效攻击×1.0 = 10 的整数倍";
}

// ── 契约 9: tiny_shield 减伤永不超过原值, 且确实会触发 ───────
// chance 0.1 / value 0.5 → 命中时 100 → 50; 1000 次内必然至少触发一次。
TEST(RelicEffect, DamageReductionAppliesToIncomingNotOutgoing) {
    load_defs();
    auto player = make_player();
    player->add_relic("tiny_shield", PersistenceScope::RUN);

    // P2: 旧实现把减伤作用于玩家出伤 (自己伤害减半) — 现在出伤不受影响.
    DamageContext ctx;
    ctx.final_damage = 100;
    for (int i = 0; i < 100; ++i)
        RelicEffectProcessor::static_on_pre_damage(ctx, player.get());
    EXPECT_EQ(ctx.final_damage, 100) << "小圆盾不得削减玩家自己的输出";

    // 受伤路径才减伤.
    int min_after = 1000000, max_after = 0;
    for (int i = 0; i < 1000; ++i) {
        int dmg = 100;
        RelicEffectProcessor::static_on_incoming_damage(player.get(), dmg);
        min_after = std::min(min_after, dmg);
        max_after = std::max(max_after, dmg);
    }
    EXPECT_LE(max_after, 100) << "减伤不得放大伤害";
    EXPECT_EQ(min_after, 50) << "受伤时应为 100 × (1 - 0.5)";
    EXPECT_LT(min_after, max_after) << "1000 次内减伤从未触发";
}
