// P2: 楼层配置统一真源契约
// 回归: floor_config.json 曾无加载器, 改 JSON 不影响游戏, 且与 C++ 表漂移.
#include <gtest/gtest.h>

#include <string>

#include "floor_config.h"

TEST(FloorConfig, LoadsAllFifteenFloorsFromJson) {
    ASSERT_TRUE(load_floor_configs("resources/floor_config.json"));
    const FloorConfig* f1 = get_floor_config(1);
    ASSERT_NE(f1, nullptr);
    EXPECT_EQ(f1->monster_count, 3);
    EXPECT_EQ(f1->special_room_count, 3);
    EXPECT_EQ(f1->enemy_weights[0], 96);
    EXPECT_FLOAT_EQ(f1->hp_mult, 1.0f);
    EXPECT_FALSE(f1->is_boss);
    EXPECT_STREQ(f1->bgm, "prison");
    EXPECT_NE(f1->story_msg, nullptr);

    const FloorConfig* f5 = get_floor_config(5);
    EXPECT_TRUE(f5->is_boss);
    EXPECT_EQ(f5->story_msg, nullptr) << "null story 必须保持 nullptr";
    EXPECT_EQ(f5->arena_density, 2);

    const FloorConfig* f15 = get_floor_config(15);
    EXPECT_EQ(f15->chapter, 2);
    EXPECT_EQ(f15->fov_radius, 0);
    EXPECT_STREQ(f15->bgm, "boss");
}

TEST(FloorConfig, MissingFileKeepsPreviousTable) {
    ASSERT_TRUE(load_floor_configs("resources/floor_config.json"));
    const int mc = get_floor_config(2)->monster_count;
    EXPECT_FALSE(load_floor_configs("resources/__does_not_exist__.json"));
    EXPECT_EQ(get_floor_config(2)->monster_count, mc) << "失败加载不得清空配置";
}

TEST(FloorConfig, ReloadIsIdempotent) {
    ASSERT_TRUE(load_floor_configs("resources/floor_config.json"));
    const FloorConfig a = *get_floor_config(6);
    ASSERT_TRUE(load_floor_configs("resources/floor_config.json"));
    const FloorConfig b = *get_floor_config(6);
    EXPECT_EQ(a.monster_count, b.monster_count);
    EXPECT_FLOAT_EQ(a.hp_mult, b.hp_mult);
    EXPECT_FLOAT_EQ(a.team_coop_chance, b.team_coop_chance);
    EXPECT_EQ(a.enemy_weights[5], b.enemy_weights[5]);
}

TEST(FloorConfig, JsonMatchesRuntimeDefaults) {
    // 迁移基线: JSON 由当前 C++ 表生成, 加载前后数值必须一致 (体验不变).
    const FloorConfig before = *get_floor_config(9);
    ASSERT_TRUE(load_floor_configs("resources/floor_config.json"));
    const FloorConfig after = *get_floor_config(9);
    EXPECT_EQ(before.monster_count, after.monster_count);
    EXPECT_FLOAT_EQ(before.hp_mult, after.hp_mult);
    EXPECT_FLOAT_EQ(before.atk_mult, after.atk_mult);
    EXPECT_EQ(before.special_room_count, after.special_room_count);
    EXPECT_EQ(before.is_rest_floor, after.is_rest_floor);
    for (int i = 0; i < 12; i++)
        EXPECT_EQ(before.enemy_weights[i], after.enemy_weights[i]) << i;
}
