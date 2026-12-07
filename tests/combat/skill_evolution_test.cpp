// P2-evo: 技能进化承诺契约
// 覆盖: 可实现的进化真的有效果 / 不可实现的文案不得再夸大.
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "entities/skill.h"
#include "entities/player.h"
#include "entities/monster.h"
#include "systems/combat_system.h"
#include "data/skill_defs.h"

// main.cpp 中的字体全局在测试中桩化
Font g_font = {0};
Font g_font_small = {0};
bool g_font_loaded = false;

namespace {

std::unique_ptr<Monster> make_target(int hp) {
    auto m = std::make_unique<Monster>(16, 40, "测试怪", hp, 5, 0, 0, RED);
    m->combat.current_hp = hp;
    m->combat.is_alive = true;
    return m;
}

bool has_buff(const Monster* m, const char* id) {
    for (const auto& b : m->active_buffs)
        if (b.id == id) return true;
    return false;
}

}  // namespace

// 火球 Lv2「燃烧地面 DOT」: 必须真的给命中目标挂上燃烧.
TEST(SkillEvolution, FireballLv2AppliesBurn) {
    ASSERT_TRUE(load_buff_defs("resources/buffs.json"));
    Player caster(0, 0, 200, 200, 10, 5, 3);
    auto target = make_target(500);
    FireballSkill sk;
    sk.evolution_level = 2;
    std::vector<Monster*> targets{target.get()};
    sk.execute(&caster, targets, nullptr, false);
    EXPECT_TRUE(has_buff(target.get(), "burn"))
        << "Lv2 进化承诺燃烧, 实际未施加";
}

// 血刃 Lv1「Bleed 层数+1」: 变体 id 分支必须真的施加流血.
TEST(SkillEvolution, BloodSlashLv1AppliesBleed) {
    ASSERT_TRUE(load_buff_defs("resources/buffs.json"));
    Player caster(0, 0, 200, 200, 10, 5, 3);
    caster.direction = Direction::DOWN;
    auto target = make_target(500);
    SlashSkill sk;
    sk._skill_id = "blood_slash";
    sk.evolution_level = 1;
    std::vector<Monster*> targets{target.get()};
    sk.execute(&caster, targets, nullptr, false);
    EXPECT_TRUE(has_buff(target.get(), "bleed")) << "血刃 Lv1 应施加流血";
}

// 冰锋 Lv2「命中时 25% 概率冻结」: 多次采样内必须出现冻结.
TEST(SkillEvolution, FrostEdgeLv2CanFreeze) {
    ASSERT_TRUE(load_buff_defs("resources/buffs.json"));
    Player caster(0, 0, 200, 200, 10, 5, 3);
    caster.direction = Direction::DOWN;
    SlashSkill sk;
    sk._skill_id = "frost_edge";
    sk.evolution_level = 2;
    bool froze = false;
    for (int i = 0; i < 200 && !froze; ++i) {
        auto target = make_target(500);
        std::vector<Monster*> targets{target.get()};
        sk.execute(&caster, targets, nullptr, false);
        froze = has_buff(target.get(), "freeze");
    }
    EXPECT_TRUE(froze) << "200 次采样从未冻结, 进化未生效";
}

// 影切 Lv3「20% HP 以下即死」: 非 Boss 处决, Boss 豁免.
TEST(SkillEvolution, ShadowSliceLv3ExecutesLowHpNonBoss) {
    ASSERT_TRUE(load_buff_defs("resources/buffs.json"));
    Player caster(0, 0, 200, 200, 1, 0, 0);
    caster.direction = Direction::DOWN;
    auto target = std::make_unique<Monster>(16, 40, "测试怪", 10000, 5, 0, 0, RED);
    target->combat.max_hp = 10000;
    target->combat.current_hp = 1900;   // 19%
    target->combat.is_alive = true;
    ShadowStrikeSkill sk;
    sk._skill_id = "shadow_slice";
    sk.evolution_level = 3;
    std::vector<Monster*> targets{target.get()};
    sk.execute(&caster, targets, nullptr, false);
    EXPECT_FALSE(target->combat.is_alive) << "Lv3 应处决 20% 以下目标";

    auto boss = std::make_unique<Monster>(16, 40, "Boss", 10000, 5, 0, 0, RED);
    boss->combat.max_hp = 10000;
    boss->combat.current_hp = 1900;
    boss->combat.is_alive = true;
    boss->is_boss = true;
    std::vector<Monster*> btargets{boss.get()};
    sk.execute(&caster, btargets, nullptr, false);
    EXPECT_TRUE(boss->combat.is_alive) << "Boss 必须豁免即死";
}

// 文案只允许写共享实现真正做到的事 (混合策略的"改文案"部分).
TEST(SkillEvolution, DescriptionsMatchImplementedReality) {
    ASSERT_TRUE(load_skill_defs("resources/skills.json"));
    const SkillDef* chain = get_skill_def("chain_lightning");
    ASSERT_NE(chain, nullptr);
    ASSERT_EQ(chain->evolutions.size(), 3u);
    EXPECT_EQ(chain->evolutions[1].desc.find("概率"), std::string::npos)
        << "代码是首目标必定眩晕, 不得写概率";
    const SkillDef* summon = get_skill_def("summon_spirit");
    ASSERT_NE(summon, nullptr);
    ASSERT_EQ(summon->evolutions.size(), 3u);
    EXPECT_EQ(summon->evolutions[2].desc.find("爆炸"), std::string::npos)
        << "召唤物无死亡钩子, 不得承诺死亡爆炸";
}
