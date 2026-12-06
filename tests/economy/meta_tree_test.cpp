// P2-meta: 局外天赋购买逻辑契约
// 覆盖: 费用公式 / 余额不足零修改 / 满级拒绝 / 购买原子持久化 / readonly 拒绝
#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "game/meta_progression.h"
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
    // meta_nodes.json: hp_bonus cost_base=2 cost_scale=2 → 2,4,6,8,10
    EXPECT_EQ(g_meta.node_cost("hp_bonus"), 2);
    EXPECT_EQ(g_meta.node_level("hp_bonus"), 0);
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
    for (int i = 0; i < max_lv; ++i)
        ASSERT_TRUE(g_meta.purchase_node("potion_start")) << i;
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
