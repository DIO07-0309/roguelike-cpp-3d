// P2-meta: 局外天赋购买逻辑契约
// 覆盖: 费用公式 / 余额不足零修改 / 满级拒绝 / 购买原子持久化 / readonly 拒绝
#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "game/meta_progression.h"
#include "game/build_score.h"
#include "game/entities/player.h"
#include "game/systems/combat_system.h"
#include "data/meta_node_defs.h"

namespace {

// 备份并恢复磁盘 meta 存档 + 内存 meta 状态, 测试购买不污染真实存档.
struct MetaGuard {
    std::string backup;
    bool had_file = false;

    MetaGuard() {
        std::ifstream in("saves/meta_save.json");
        if (in.is_open()) {
            had_file = true;
            backup.assign(std::istreambuf_iterator<char>(in), {});
        }
        MetaSystem::g_readonly = false;
        load_meta_node_defs("resources/meta_nodes.json");
        g_meta.load_from_defs();
        g_meta.load();
    }
    ~MetaGuard() {
        if (had_file) {
            std::ofstream out("saves/meta_save.json");
            out << backup;
        } else {
            std::remove("saves/meta_save.json");
        }
        MetaSystem::g_readonly = false;
        g_meta.load();
    }
};

}  // namespace

TEST(MetaTree, CostFormulaFollowsJson) {
    MetaGuard guard;
    // meta_nodes.json: hp_bonus cost_base=2 cost_scale=2, max_level=5
    // 不假设存档等级为 0 (测试机可能有进度): 断言与当前等级自洽.
    const int lv = g_meta.node_level("hp_bonus");
    const int expected = (lv >= 5) ? -1 : 2 + lv * 2;
    EXPECT_EQ(g_meta.node_cost("hp_bonus"), expected) << "lv=" << lv;
    EXPECT_EQ(g_meta.node_cost("__unknown__"), -1);
}

TEST(MetaTree, PurchaseDeductsExactlyCost) {
    MetaGuard guard;
    g_meta.add_currency({100, 0, 0});
    const int soul_before = g_meta.currency().soul_fragments;
    const int cost = g_meta.node_cost("atk_bonus");
    ASSERT_TRUE(g_meta.purchase_node("atk_bonus"));
    EXPECT_EQ(g_meta.node_level("atk_bonus"), 1);
    EXPECT_EQ(g_meta.currency().soul_fragments, soul_before - cost);
}

TEST(MetaTree, InsufficientSoulsChangesNothing) {
    MetaGuard guard;
    // 花光所有碎片, 再尝试购买
    for (const char* id : {"hp_bonus", "atk_bonus"}) {
        while (g_meta.node_cost(id) > 0 &&
               g_meta.currency().soul_fragments >= g_meta.node_cost(id))
            ASSERT_TRUE(g_meta.purchase_node(id));
    }
    const int soul = g_meta.currency().soul_fragments;
    const int lv = g_meta.node_level("gold_start");
    if (g_meta.node_cost("gold_start") > soul) {
        EXPECT_FALSE(g_meta.purchase_node("gold_start"));
        EXPECT_EQ(g_meta.currency().soul_fragments, soul) << "失败不得扣碎片";
        EXPECT_EQ(g_meta.node_level("gold_start"), lv) << "失败不得升级";
    }
}

TEST(MetaTree, MaxLevelRejected) {
    MetaGuard guard;
    g_meta.add_currency({9999, 0, 0});
    const int max_lv = 3;  // potion_start max_level=3
    // 从当前等级买满 (测试机存档可能已有等级, 不假设 0)
    for (int lv = g_meta.node_level("potion_start"); lv < max_lv; ++lv)
        ASSERT_TRUE(g_meta.purchase_node("potion_start")) << "lv " << lv;
    EXPECT_EQ(g_meta.node_level("potion_start"), max_lv);
    EXPECT_EQ(g_meta.node_cost("potion_start"), -1) << "满级费用应为 -1";
    const int soul = g_meta.currency().soul_fragments;
    EXPECT_FALSE(g_meta.purchase_node("potion_start"));
    EXPECT_EQ(g_meta.currency().soul_fragments, soul);
}

TEST(MetaTree, PurchasePersistsAcrossReload) {
    MetaGuard guard;
    g_meta.add_currency({50, 0, 0});
    ASSERT_TRUE(g_meta.purchase_node("crit_bonus"));
    const int lv = g_meta.node_level("crit_bonus");
    const int soul = g_meta.currency().soul_fragments;
    g_meta.load();  // 从磁盘重读
    EXPECT_EQ(g_meta.node_level("crit_bonus"), lv) << "等级未落盘";
    EXPECT_EQ(g_meta.currency().soul_fragments, soul) << "余额与等级不一致";
}

// run 快照优先: 局中购买不改变本局加成 (旧档无快照才回退当前值).
TEST(MetaTree, RunSnapshotWinsOverCurrentLevels) {
    MetaGuard guard;
    g_meta.add_currency({50, 0, 0});
    Player p(0, 0, 200, 100, 10, 5, 3);
    p.has_meta_snapshot = true;
    const int idx = g_meta.node_index("hp_bonus");
    ASSERT_GE(idx, 0);
    p.meta_snapshot[idx] = 5;                       // 本局开始时的等级
    ASSERT_TRUE(g_meta.purchase_node("hp_bonus"));  // 局中又买了一级
    EXPECT_EQ(g_meta.node_level("hp_bonus"), 1);     // 账号等级已变
    EXPECT_FLOAT_EQ(meta_bonus_for(&p, "hp_bonus"), 0.10f) << "必须用快照, 不是当前值";
    p.has_meta_snapshot = false;                     // 旧档兼容: 回退当前值
    EXPECT_FLOAT_EQ(meta_bonus_for(&p, "hp_bonus"), 0.02f);
}

// Buff 时长只延长增益, 绝不延长中毒/眩晕这类负面效果.
TEST(MetaTree, BuffDurationOnlyExtendsBeneficialBuffs) {
    MetaGuard guard;
    ASSERT_TRUE(load_buff_defs("resources/buffs.json"));
    Player p(0, 0, 200, 100, 10, 5, 3);
    p.has_meta_snapshot = true;
    p.meta_snapshot[g_meta.node_index("buff_dur")] = 2;  // +10%
    apply_buff(&p, "attack_up", 1);
    apply_buff(&p, "poison", 1);
    float up = -1.0f, poison = -1.0f;
    for (const auto& b : p.active_buffs) {
        if (b.id == "attack_up") up = b.remaining;
        if (b.id == "poison")    poison = b.remaining;
    }
    ASSERT_GT(up, 0.0f);
    ASSERT_GT(poison, 0.0f);
    EXPECT_GT(up, get_buff_def("attack_up")->duration) << "增益应被延长";
    EXPECT_FLOAT_EQ(poison, get_buff_def("poison")->duration) << "负面效果不得被延长";
}

// 构筑速度降低成型门槛, 且不改动 int 分数存储.
TEST(MetaTree, BuildSpeedLowersConfirmationGate) {
    BuildScore bs;
    bs.add(BuildTag::MELEE, 4);
    bs.add(BuildTag::COMBO, 2);
    EXPECT_EQ(bs.identify(), BuildType::NONE) << "默认门槛下不该成型";
    bs.speed_scale = 1.5f;  // +50% 构筑速度
    EXPECT_EQ(bs.identify(), BuildType::BERSERKER) << "高构筑速度应更早确认";
    EXPECT_EQ(bs.get(BuildTag::MELEE), 4) << "不得改动原始分数";
}

TEST(MetaTree, ReadonlyRejectsPurchaseAndBonus) {
    MetaGuard guard;
    g_meta.add_currency({50, 0, 0});
    MetaSystem::g_readonly = true;
    const int lv = g_meta.node_level("exp_bonus");
    const int soul = g_meta.currency().soul_fragments;
    EXPECT_FALSE(g_meta.purchase_node("exp_bonus"));
    EXPECT_EQ(g_meta.node_level("exp_bonus"), lv);
    EXPECT_EQ(g_meta.currency().soul_fragments, soul);
    EXPECT_FLOAT_EQ(g_meta.permanent_bonus("exp_bonus"), 0.0f)
        << "sim/自动化下局外加成必须为 0";
    MetaSystem::g_readonly = false;
    ASSERT_TRUE(g_meta.purchase_node("exp_bonus"));
    EXPECT_GT(g_meta.permanent_bonus("exp_bonus"), 0.0f);
}
