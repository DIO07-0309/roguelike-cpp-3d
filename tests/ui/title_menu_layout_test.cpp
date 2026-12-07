// P2-UI: 标题菜单面板布局契约
// 回归: 加入「局外成长」后 7 个选项曾溢出固定 320px 面板.
#include <gtest/gtest.h>

#include "scenes/title_scene.h"

// main.cpp 中的字体全局在测试中桩化 (title_scene.cpp 引用)
Font g_font = {0};
Font g_font_small = {0};
bool g_font_loaded = false;

namespace {
// 与 title_scene.cpp 的绘制常量保持一致 (kMenuTopPad/kMenuHeaderGap/行高/项高)
constexpr float kTopPad = 44.0f;
constexpr float kHeaderGap = 28.0f;
constexpr float kRowH = 38.0f;
constexpr float kItemH = 34.0f;

float last_item_bottom(const Rectangle& pr, int count) {
    const float first_y = pr.y + kTopPad + kHeaderGap;
    return first_y + (count - 1) * kRowH + kItemH;
}
}  // namespace

TEST(TitleMenuLayout, EveryItemFitsInsidePanel) {
    for (int count = 1; count <= 10; ++count) {
        const Rectangle pr = TitleScene::menu_panel_rect(960, count);
        EXPECT_LE(last_item_bottom(pr, count), pr.y + pr.height)
            << "count=" << count << " 最后一项溢出面板";
    }
}

TEST(TitleMenuLayout, SevenItemsDoNotOverflow) {
    // 当前 7 项 (新游戏/继续/选关/局外成长/教程/全屏/退出)
    const Rectangle pr = TitleScene::menu_panel_rect(960, 7);
    EXPECT_LE(last_item_bottom(pr, 7), pr.y + pr.height);
}

TEST(TitleMenuLayout, PanelGrowsWithItemCount) {
    EXPECT_LT(TitleScene::menu_panel_rect(960, 6).height,
              TitleScene::menu_panel_rect(960, 7).height);
}

TEST(TitleMenuLayout, HorizontallyCentered) {
    const Rectangle pr = TitleScene::menu_panel_rect(960, 7);
    EXPECT_FLOAT_EQ(pr.x * 2.0f + pr.width, 960.0f);
}
