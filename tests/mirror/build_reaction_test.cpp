// B5: 构筑专属镜像反应 — 反制表与触发判定契约
// 覆盖: 12 构筑都有台词/配置, NONE 无反应, 触发需全部信号, 只触发一次.
#include <gtest/gtest.h>

#include <string>

#include "game/director/mirror_combat_director.h"

TEST(BuildReaction, EveryBuildHasCounterAndLine) {
    for (int i = 1; i <= (int)BuildType::SUMMON_LORD; ++i) {
        const BuildCounter c = MirrorCombatDirector::counter_for_build((BuildType)i);
        ASSERT_NE(c.line, nullptr) << "BuildType " << i << " 缺台词";
        EXPECT_GT(std::string(c.line).size(), 0u) << "BuildType " << i;
        EXPECT_GE(c.dist_scale, 0.8f) << "不得过度拉开距离";
        EXPECT_LE(c.dist_scale, 1.2f) << "不得过度压缩距离";
    }
}

TEST(BuildReaction, NoneHasNoReaction) {
    const BuildCounter c = MirrorCombatDirector::counter_for_build(BuildType::NONE);
    EXPECT_EQ(c.line, nullptr);
    EXPECT_EQ(c.tactic, MirrorTactic::ADAPTIVE);
    EXPECT_EQ(c.skill_type_bias, -1);
}

TEST(BuildReaction, TriggerRequiresAllSignals) {
    BuildReactionState ok;
    ok.observing = false;
    ok.combat_time = 5.1f;
    ok.skill_actions = 2;
    EXPECT_TRUE(MirrorCombatDirector::should_trigger_build_reaction(
        ok, BuildType::BERSERKER, 0.5f)) << "全部信号满足应触发";

    BuildReactionState no_actions;  // 没有核心循环动作
    no_actions.observing = false;
    no_actions.combat_time = 9.0f;
    EXPECT_FALSE(MirrorCombatDirector::should_trigger_build_reaction(
        no_actions, BuildType::BERSERKER, 0.9f));

    BuildReactionState observing = ok;  // 观察期不暴露
    observing.observing = true;
    EXPECT_FALSE(MirrorCombatDirector::should_trigger_build_reaction(
        observing, BuildType::BERSERKER, 0.9f));

    BuildReactionState early = ok;  // 观察期 5s 未满
    early.combat_time = 1.0f;
    EXPECT_FALSE(MirrorCombatDirector::should_trigger_build_reaction(
        early, BuildType::BERSERKER, 0.9f));

    EXPECT_FALSE(MirrorCombatDirector::should_trigger_build_reaction(
        ok, BuildType::NONE, 0.9f)) << "无构筑身份不反应";
    EXPECT_FALSE(MirrorCombatDirector::should_trigger_build_reaction(
        ok, BuildType::BERSERKER, 0.39f)) << "构筑未成立不反应";
}

TEST(BuildReaction, FiresOnlyOnce) {
    BuildReactionState st;
    st.observing = false;
    st.combat_time = 6.0f;
    st.attack_actions = 6;   // 攻击路径同样满足
    ASSERT_TRUE(MirrorCombatDirector::should_trigger_build_reaction(
        st, BuildType::FIRE_MAGE, 0.7f));
    st.reacted = true;
    EXPECT_FALSE(MirrorCombatDirector::should_trigger_build_reaction(
        st, BuildType::FIRE_MAGE, 0.7f)) << "识别后不得重复触发";
}

// 8 秒周期: 前 4 秒反制, 后 4 秒破绽 (玩家可反制/诱导).
TEST(BuildReaction, WindowAlternatesCounterAndOpening) {
    EXPECT_FALSE(MirrorCombatDirector::build_window_active(false, 0.0f))
        << "未识别时没有窗口";
    EXPECT_TRUE(MirrorCombatDirector::build_window_active(true, 0.0f));
    EXPECT_TRUE(MirrorCombatDirector::build_window_active(true, 3.9f));
    EXPECT_FALSE(MirrorCombatDirector::build_window_active(true, 4.0f))
        << "后 4 秒必须是破绽窗口";
    EXPECT_FALSE(MirrorCombatDirector::build_window_active(true, 7.9f));
    EXPECT_TRUE(MirrorCombatDirector::build_window_active(true, 8.0f))
        << "周期必须回绕";
}

// 克制原则: 反应只改战术配置, 不得出现"取消构筑"的字段 (如免疫/伤害倍率).
TEST(BuildReaction, CounterNeverGrantsPower) {
    for (int i = 1; i <= (int)BuildType::SUMMON_LORD; ++i) {
        const BuildCounter c = MirrorCombatDirector::counter_for_build((BuildType)i);
        EXPECT_LE(c.dist_scale, 1.2f) << "不得靠拉远距离让构筑完全失效";
        EXPECT_GE(c.dist_scale, 0.8f) << "不得无限贴近";
        EXPECT_TRUE(c.skill_type_bias == -1 || (c.skill_type_bias >= 0 && c.skill_type_bias <= 4));
    }
}
