# 三段连击视觉差异化 — 设计文档

> 日期：2026-11-30 · 状态：**已实现并审图通过（颜色分层 + 真实判定形状 + 打击感分段）** · 用户目标：**实战中一眼分清三段连击的轻/强/重，且特效范围严格对应判定范围**
>
> **最终结论（2026-12-02）**：切片 1 颜色分层（冷银白/亮金/橙红）+ 切片 2 按真实判定几何画形状（矩形/扇形/胶囊）全部达成——对照图 `art_src/preview/combo_shapes_final.png` 三段形状与配色一眼可辨。尺寸严格取 `AttackGeometry` 原值（`range_px`/`width_px`），不乘任何表现系数。
>
> **切片 2 技术曲折与根因**：初版用裸 rlGL 三角扇 / `DrawTriangle3D` / 默认纹理 / flush / depth 配方全部不可见；对照实验证明 raylib 高级 API（`DrawPlane`/`DrawCube`/`DrawCylinder`）在 fx pass 全部可见。根因 = 裸 rlGL 绕过 raylib 批次管理（`rlCheckRenderBatchLimit`），在 fx pass 堆积大量 DrawCylinder 顶点后几何未提交。最终改用 `DrawPlane` + 矩阵栈旋转拼形状（SECTOR 窄片辐射 / RECTANGLE 单矩形 / CAPSULE 矩形+两端圆盘），审图通过。

> **切片 3 打击感分段（2026-12-03 实现）**：① 空挥震屏从 `{3,6,14}` 降为 `{2,2,3}` 并统一乘 `theme.camera.shake_scale`，消除 `trigger_shake` 的 max 合并让 stage2 空挥(14)压过命中档(3/4/5/8)的倒挂；② `HEAVY_HIT` 0.075→0.09，三段顿帧明确压过暴击 0.07 且低于击杀 0.14（升级顿帧共用此常量，同步变长 15ms，语义自洽）；③ stage2 命中时 `spawn_label("重击!")`，复用已有 `DamageFloat.label` 绘制路径，零签名改动。
>
> **用户红线（2026-12-01）**：特效尺寸/形状必须与真实伤害判定范围一致，不能为差异化乱乘系数/乱画。切片 1 初版的 `combo_size_scale`（×0.85/1.3/2.0）已撤销——它破坏了 `player_controller` 按 `AttackGeometry` 算好的半径。差异化只靠**颜色** + **按真实形状画**（非改尺寸）。

## 一、意图与 why

玩家反馈：实战中分不清三段连击的轻重差异。调查确认 C++ 层三段特效参数写得极细（半径/颜色/粒子/时长/层数都有差异），但 3D 渲染通道把差异大面积抹掉——根因在下节。

## 二、根因（调查报告，file:line）

1. **【主因】3D 通道硬编码 tint 覆盖逐段颜色**（`hd2d_scene_builder.cpp:738-759` 等）：剑三段在 C++ 是 `{200,200,100}`/`{220,220,120}`/`{255,240,200}`，3D 里统一变成 `{255,240,200}`/`{255,250,220}`/`{255,255,240}`——色差≤15，人眼不可辨。
2. **【主因】形状降维**：`slash_arc_1/2/3` 在 3D 全是 `FX_RING_3D` 圆柱环（`hd2d_scene_builder.cpp:738-759`），设计文档 A9 承诺的"单弧/双弧/三连弧"一个没实现；三段看起来是三个半径略不同的光圈（尺寸仅 ×1.0/1.2/1.5）。
3. **【主因】脉冲洗掉差异**：所有环乘同一 `pulse=0.8+0.2sin(t*5)`（`hd2d_renderer.cpp:910`），时长 0.30/0.32/0.35s，连续挥击前段未消退就叠加，糊成一团。
4. **打击感层不同步**：两次 `trigger_shake` 被 `max` 吞并（`player_controller.cpp:761-764` vs `:1002-1003`，`presentation_system_director.cpp:54-57`）；暴击 freeze 0.07s 短于 stage2 的 0.075s（`combat_feel.h:54-61`）；飘字完全不分段（`player_controller.cpp:685-691`）。
5. **数据契约断裂**：`weapons.json` 的 `vfx_recipe`/`camera_shake`/`sfx` 是死数据（解析后零消费者，`weapon_defs.cpp:29`）。

## 三、方案（纯视觉，不动 gameplay/判定/2D）

### 切片 1 — 颜色分层（已完成，审图通过）
1. **停止覆盖武器 tint**：`hd2d_scene_builder.cpp` 的 `fx_append_effect` 用 `combo_tier(kind)` 白名单，武器 kind 用 `combo_tint(tier)` 高对比色（冷银白/亮金/橙红，两两色差 >120）；非武器 kind 保留原逻辑。
2. **尺寸/位置绝不动**：严格保持 `player_controller` 按 `AttackGeometry` SSOT 算好的 radius/origin——所有武器 VFX 半径都从 `ctx.geo.range_px` 派生，特效范围 == 伤害判定范围。初版的 `combo_size_scale` 已撤销。
3. **审图结果**：三段对照图（`combo_sword_stage{0,1,2}.png`）颜色一眼可辨，达标。

### 切片 2 — 按真实判定几何画形状（3D 侧）
**红线：形状/范围严格来自真实判定，不为"好看"改动尺寸。** 为此给 `Effect` 新增 `hit_shape`/`width_px`/`origin`（带默认值，不破坏现有聚合初始化），`player_controller` 用 `stamp_weapon_geometry()` 把 `AttackGeometry` SSOT 盖到武器特效上（已实施）。

新增 `FX_ARC_3D` kind：按 `hit_shape` 画**与判定一致**的形状（复用现有 rlGL 三角扇路径，不新增 mesh/纹理）：
- `SECTOR`（剑 stage1）→ 扇形：半径=`radius`、半角=`width_px`（度）、朝向=`Effect.direction`
- `RECTANGLE`（剑 stage0）→ 朝向前伸矩形：长度=`radius`、半宽=`width_px`
- `CAPSULE`（剑 stage2）→ 胶囊：长度=`radius`、半径=`width_px`
- 三段同为圆环的现状由此变成"矩形/扇形/胶囊"真差异——**差异来自真实形状不同，而非乱调尺寸**。
- 方向由 `Effect.direction` 映射角度，与攻击朝向一致；复用现有 `FX_PARTICLE` 做拖尾。

### 切片 3 — 打击感统一
1. 删 `player_controller.cpp:761-764` 的第一次 shake，改为 `_apply_post_hit` 里统一一个带 `stage`+`whiff` 的函数计算 shake（应用 `theme.shake_scale`），让 `{3,6,14}` 段位差异真正生效。
2. `combat_feel.h` 调序：stage2 重击 freeze 明确长于暴击（如 stage2=0.10s、暴击=0.07s），KILL 仍最高。
3. 飘字分段：stage2 命中加专用标签（如 `spawn_label("重!", 橙红)`），用现有 `PresentationSystemDirector::spawn_label`；不改伤害数值。

### 切片 4 — 对照图 + 闸门
1. 用现有确定性动画时间覆写（`game_scene.cpp:2997-3000` 的 `--anim-time`）截取同一武器 0/1/2 段对照图，存 `art_src/preview/combo_<weapon>_stage{0,1,2}.png`。
2. 加数值闸门：三段 tint 两两色差 >60、尺寸比 stage2/stage0 >1.5、三段 kind 形态标识互异。
3. 人工审图确认一眼可辨。

## 四、约束与红线

- **不碰 2D 遗留绘制路径**（`game_renderer.cpp`），只改 `rendering3d/`。
- 不改任何 gameplay 数值（伤害/判定/节奏/冷却/范围）——所有改动在表现层。
- 不新增第三方库、不新增纹理（拖尾复用现有 `FX_PARTICLE`）。
- 函数 ≤40 行、单一职责、语义命名、`#pragma once`（CLAUDE.md）。
- 每次改动后构建 + ctest + 审图。

## 五、验收标准

- 三段 tint 两两色差 >60（闸门）；三段尺寸比 >1.5（闸门）；三段形态标识互异（闸门）。
- 对照图人工审图：同一武器 0/1/2 段一眼可辨轻/强/重。
- 打击感：stage2 freeze 长于暴击；飘字有"重!"标签；震屏段位差异生效。
- ctest 全量绿、fn_length 0、validator 0/0、桌面包同步。

## 七、Builder 审查后的决定（用户已拍板 + 实施者决定）

### 用户拍板
1. **一个里程碑，切片间审图闸门**：同一分支按切片 1→2→3→4 推进，每片构建 + 审图后你确认再下一片；全部完成前不提交。
2. **FX_ARC_3D 复用现有 rlGL 扇形绘制**：用 `_draw_cone_fan` 的 `rlBegin(RL_TRIANGLES)` 三角扇路径 + 加高度做抬起弧段，不新增 mesh/纹理/库。平面扇而非厚圆柱。
3. **debug hook 生成对照图**：加仅调试用 hook 强制 combo stage 0/1/2 + 钉死 `Effect.elapsed`，用现有 `--autoshot` 截三张图，可复现。
4. **打击层级 stage2 > 暴击但克制**：stage2 freeze 0.09s、暴击 0.07s、击杀仍最高；theme bonus 保留；同步改 `combat_feel_test` 断言。

### 实施者决定
5. **tint 白名单**：武器 kind 集合 `slash_arc_1/2/3`、`smash_impact_1/3`、`whip_arc_1/2/3`、`pierce_beam_1/2/3`、`bolt_spread_1/2/3*` 为武器专属（确认无 Boss/技能复用），用 kind 白名单跳过 tint 覆盖；其它 kind 保留原硬编码 tint。不动 `Effect` 结构。
6. **朝向接线**：`Effect::direction`（Direction 枚举）在 `fx_append_effect` 映射到 `HD2DDrawItem::fan_angle`（弧度）：UP=-π/2、DOWN=π/2、LEFT=π、RIGHT=0，供 `FX_ARC_3D` 使用。复用现成字段，不加新字段。
7. **空挥震屏保留**：不删第一次 shake；改为统一出口——空挥按 stage 给 `{3,6,14}`，命中按 `hit_feel_for` 且乘 `theme.shake_scale`，避免 `max` 吞并。重写 `combat_feel_test` 相关断言。
8. **测试范围**：`tests/combat/combat_feel_test.cpp` 在范围内可改；golden baseline（sim）不依赖这些渲染/手感常数，不动。

## 六、风险与诚实评估

- `FX_ARC_3D` 需新增 mesh 生成，raylib `DrawCylinder` 无扇段 API，实现有一定复杂度；若审图发现弧段不清晰，可退化为"尺寸+颜色+粒子"分层（切片 1）。
- 改 tint 覆盖逻辑可能影响非武器特效（Boss 电报等）——切片 1 需严格限定 kind 白名单，只放武器攻击 kind。
- 对照图生成依赖 `--anim-time` 确定性，需确认该机制在 headless 可用；不可用则改用手动画面截图流程。
- 用户要"一眼可辨"，最终以人工审图为准，数值闸门只是辅助。
