// P2-timing: windup/hit_frame/cancel_window 运行时契约
// 覆盖: 取消窗口边界 / 命中倒计时 / 一次性消费 / 疲劳与特殊段屏蔽.
#include <gtest/gtest.h>

#include "systems/weapon_component.h"
#include "data/weapon_defs.h"

// WeaponComponent 的 tick/finish 需要 weapons.json 已加载.
class WeaponTimingFixture : public ::testing::Test {
protected:
    void SetUp() override { load_weapon_defs("resources/weapons.json"); }
};

TEST(WeaponTiming, CancelWindowBoundary) {
    WeaponRuntime rt;
    rt.recovery_total = 0.20f;
    rt.cancel_window = 0.5f;   // 后 50% 可取消 → 剩余 <= 0.10s
    rt.recovery_timer = 0.11f;
    EXPECT_FALSE(rt.recovery_cancelable());
    rt.recovery_timer = 0.10f;
    EXPECT_TRUE(rt.recovery_cancelable());
    rt.recovery_timer = 0.0f;
    EXPECT_TRUE(rt.recovery_cancelable());
}

TEST(WeaponTiming, ZeroCancelRequiresFullRecovery) {
    WeaponRuntime rt;
    rt.recovery_total = 0.30f;
    rt.cancel_window = 0.0f;
    rt.recovery_timer = 0.01f;
    EXPECT_FALSE(rt.recovery_cancelable()) << "cancel_window=0 必须等满";
    rt.recovery_timer = 0.0f;
    EXPECT_TRUE(rt.recovery_cancelable());
}

TEST(WeaponTiming, FatigueAndSpecialBlockCancel) {
    WeaponRuntime rt;
    rt.recovery_total = 0.20f;
    rt.cancel_window = 1.0f;
    rt.recovery_timer = 0.0f;
    rt.in_fatigue = true;
    EXPECT_FALSE(rt.recovery_cancelable());
    rt.in_fatigue = false;
    rt.special.active = true;
    EXPECT_FALSE(rt.recovery_cancelable());
}

TEST(WeaponTiming, PendingHitCountsDownToZero) {
    WeaponRuntime rt;
    rt.hit_pending = true;
    rt.pending_hit_timer = 0.05f;
    rt.tick(0.02f);
    EXPECT_NEAR(rt.pending_hit_timer, 0.03f, 1e-5f);
    rt.tick(0.10f);
    EXPECT_FLOAT_EQ(rt.pending_hit_timer, 0.0f) << "不得为负";
    EXPECT_TRUE(rt.hit_pending) << "倒计时结束不自动清除, 由消费方决定";
}

TEST_F(WeaponTimingFixture, BeginSetsPendingRecoveryAndSnapshot) {
    WeaponComponent wc;
    AttackStageDef st;
    st.recovery = 0.25f; st.windup = 0.04f; st.hit_frame = 0.12f; st.cancel_window = 0.5f;
    wc.begin_attack(st, 10.0, Direction::LEFT);
    const WeaponRuntime& rt = wc.runtime();
    EXPECT_TRUE(rt.hit_pending);
    EXPECT_FLOAT_EQ(rt.pending_hit_timer, 0.12f) << "取 max(windup, hit_frame)";
    EXPECT_FLOAT_EQ(rt.recovery_timer, 0.25f);
    EXPECT_FLOAT_EQ(rt.recovery_total, 0.25f);
    EXPECT_FLOAT_EQ(rt.cancel_window, 0.5f);
    EXPECT_EQ(rt.pending_dir, Direction::LEFT) << "必须是按下瞬间快照";
}

TEST_F(WeaponTimingFixture, HitFrameIsAtLeastWindup) {
    WeaponComponent wc;
    AttackStageDef st;
    st.windup = 0.20f; st.hit_frame = 0.10f;   // 数据异常: 前摇比命中晚
    wc.begin_attack(st, 0.0, Direction::DOWN);
    EXPECT_FLOAT_EQ(wc.runtime().pending_hit_timer, 0.20f) << "应取更晚者";
}

TEST_F(WeaponTimingFixture, FinishAdvancesComboWithoutResettingRecovery) {
    WeaponComponent wc;
    AttackStageDef st;
    st.recovery = 0.30f; st.hit_frame = 0.10f;
    wc.begin_attack(st, 5.0, Direction::RIGHT);
    wc.tick(0.05f);
    const float rec = wc.runtime().recovery_timer;
    const int combo = wc.runtime().combo_index;
    wc.finish_attack(5.1);
    EXPECT_EQ(wc.runtime().combo_index, (combo + 1) % 3) << "命中应推进连段";
    EXPECT_FLOAT_EQ(wc.runtime().recovery_timer, rec)
        << "recovery 从按下起算, 命中不得重设";
}

TEST_F(WeaponTimingFixture, PendingBecomesReadyAfterTimer) {
    WeaponComponent wc;
    AttackStageDef st;
    st.hit_frame = 0.10f; st.recovery = 0.30f;
    wc.begin_attack(st, 0.0, Direction::DOWN);
    wc.tick(0.05f);
    EXPECT_FALSE(wc.has_pending_hit()) << "计时未到不得结算";
    wc.tick(0.06f);
    EXPECT_TRUE(wc.has_pending_hit()) << "到点应可结算";
    wc.consume_pending_hit();
    EXPECT_FALSE(wc.has_pending_hit()) << "消费后不得再次结算";
}

TEST_F(WeaponTimingFixture, ConsumeIsOneShot) {
    WeaponComponent wc;
    EXPECT_FALSE(wc.has_pending_hit()) << "默认无待结算";
    wc.consume_pending_hit();          // 幂等, 不崩溃
    EXPECT_FALSE(wc.has_pending_hit());
    wc.cancel_pending_hit();
    EXPECT_FALSE(wc.has_pending_hit());
}
