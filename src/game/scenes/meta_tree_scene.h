#pragma once
#include "node.h"
#include "input_map.h"
#include <string>
#include <vector>

// P2-meta: 局外天赋树界面 (购买场所).
// 入口: 标题「局外成长」/ 死亡结算 M 键. 购买后立即落盘, 下一局生效.
class MetaTreeScene : public Node {
public:
    void _ready() override;
    void _render() override;
    void _input(const InputMap& input) override;
    void _process(double delta) override;

private:
    void _draw_background(int sw);
    void _draw_header(int sw);
    void _draw_rows(int sw);
    void _draw_footer(int sw, int sh);
    void _purchase_selected();
    int  _group_of(int node) const;   // 0=基础强化 1=战斗与成长

    int _selected = 0;
    int _node_count = 0;
    std::string _feedback;
    float _feedback_timer = 0.0f;
};
