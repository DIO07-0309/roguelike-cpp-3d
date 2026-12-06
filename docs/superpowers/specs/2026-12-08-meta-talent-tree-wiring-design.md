# 局外天赋树接线 — 设计文档

> 日期：2026-12-08 · 状态：**等待用户批准（尚未实现）**
> 用户目标：**让灵魂碎片有出口** —— 每次死亡都让玩家感到"离下一次胜利更近了一点"。

---

## 一、意图与 why

`meta_nodes.json` 有 10 个天赋节点、`MetaSave::node_levels[10]` 已持久化、`soul_fragments` 已累计并存档、`node_level()` / `permanent_bonus()` 已实现——但 `permanent_bonus()` 全仓零调用方，没有购买 API，也没有购买界面。玩家攒下的灵魂碎片**没有任何出口**，跨局成长是死的。

用户明确：**围绕现有数据接线，不重新设计局外成长架构。**

---

## 二、现状与证据

| 组件 | 现状 | 位置 |
|---|---|---|
| 节点数据 | 10 节点（id/name/desc/max_level/cost_base/cost_scale） | `resources/meta_nodes.json` |
| 等级存储 | `node_levels[10]` 已写入存档 `nl:` 行 | `meta_progression.h:44`、`meta_progression.cpp:126,275` |
| 货币 | `soul_fragments` 已累计并写存档 | `meta_progression.cpp:78,111,259` |
| 查询函数 | `node_level()` / `permanent_bonus()` 已实现 | `meta_progression.cpp:53-74` |
| 调用方 | **零**（grep 全仓只有定义与声明） | — |
| 购买 API | **不存在** | — |
| 购买 UI | **不存在** | — |
| 局外入口 | 死亡场景只显示 `Meta奖励: Soul +N` | `death_scene.cpp:51-55` |
| 标题菜单 | 6 项：新游戏/继续/选关/教程/全屏/退出 | `title_scene.cpp:79-86` |

---

## 三、目标 / 非目标 / 反目标

### 目标
1. **购买逻辑先正确**：原子化扣费升级持久化。
2. **10 个效果真正影响新一局**：每个节点有明确消费点，不重复叠加。
3. **独立天赋树界面**：死亡结算作推荐入口，标题作永久入口。
4. 购买后下一局生效，运行中状态不变。
5. 存档安全：余额与等级永远一致。

### 非目标
- 不新增节点、不改 `meta_nodes.json` 的 id/数值语义（除非用户后续要求）。
- 不做有前置依赖的"树形"布局（JSON 无依赖字段，不擅自创造）。
- 不做手柄/鼠标交互（项目当前键盘 only）。
- 不重做局外成长架构、不引入新货币。

### 反目标（做了就算失败）
- 扣了碎片却没升级，或升了级没扣碎片。
- 购买了但新一局毫无变化（效果没接上）。
- 同一局内加成被重复叠加（每次进房间/刷新 UI 都再加一次）。
- 购买后正在进行的这一局数值突然改变。
- 天赋树界面塞进死亡结算页面导致结算页臃肿。
- 破坏存档格式兼容（旧档可读）。

---

## 四、约束与用户已定决策

| 决策 | 来源 |
|---|---|
| 死亡结算 = 推荐入口；标题 = 永久入口；独立天赋树 = 购买场所 | 用户 |
| 不把购买界面塞进死亡结算，也不只放标题 | 用户 |
| 分组展示，不擅自创造前置依赖 | 用户 |
| 顺序：购买逻辑 → 效果消费点 → 购买界面 | 用户 |
| 购买原子化：检查上限/费用/余额，成功才扣钱升级持久化 | 用户 |
| `permanent_bonus()` 必须有明确消费链路，10 节点逐一追踪 | 用户 |
| 不重复叠加，初始化阶段应用一次 | 用户 |
| 统一下一局生效 | 用户 |
| 存档安全：余额与等级一致 | 用户 |
| 围绕现有数据接线，不重新设计架构 | 用户 |
| 函数 ≤40 行、单一职责、改前影响分析、改后 Code Review、每批 ≤300 行 | CLAUDE.md |

---

## 五、架构

### 5.1 购买 API（`MetaSystem`）

```cpp
int  node_cost(const char* id) const;      // 下一级费用; 满级返回 -1
bool purchase_node(const char* id);        // 原子购买
```

- **费用公式**：`cost(level) = cost_base + level * cost_scale`
  （level = 当前等级；第 1 级付 cost_base，第 2 级再 +cost_scale。JSON 为唯一真源。）
- **原子流程**：找到节点 → `level < max_level` → `soul >= cost` → 扣碎片 → `level++` → `save()`；
  任一检查失败返回 false 且**不做任何修改**。
- `save()` 失败时回滚内存中的碎片与等级并返回 false（不出现"扣钱没升级"）。
- `g_readonly`（sim）时拒绝购买，返回 false。
- 存档格式不变：复用已有 `nl:` 与 `soul` 字段。

### 5.2 效果应用原则（防重复叠加）

| 原则 | 做法 |
|---|---|
| 一次性初始化 | hp/atk/gold/potion 在 `_create_player_loadout()` 读取一次 |
| 纯计算读取 | exp/crit/relic/build 在计算公式中即时读取，不写回状态 |
| 每次重赋值 | buff_dur 在 `_apply_impl` 每次赋 `remaining` 时乘系数，无累积 |
| 冷却一次性 | skill_cd 在新局创建技能加成时写入一次 |
| 下一局生效 | 全部读取点都只在新局初始化或即时公式中，运行中从不重读购买结果 |

### 5.3 10 个节点的消费点映射

| id | 效果 | 消费点（文件:位置） | 应用方式 |
|---|---|---|---|
| `hp_bonus` | +2%/级 最大HP | `game_scene.cpp:246` `_create_player_loadout` | `hp = PLAYER_MAX_HP * (1+bonus)` |
| `atk_bonus` | +2%/级 攻击 | 同上 | `atk = PLAYER_ATTACK * (1+bonus)` |
| `gold_start` | +15/级 初始金币 | 同上（loadout 内） | `player->gold = (int)bonus` |
| `potion_start` | +1/级 初始药水 | `game_scene.cpp:251-253` | `3 + (int)bonus` 瓶 |
| `relic_bonus` | +2%/级 圣物掉率 | `special_room.cpp:244-247` 宝箱掉率 | `relic_chance = min(relic_chance + bonus, 0.95)` |
| `exp_bonus` | +3%/级 经验 | `game_scene_combat.cpp:52-54` xp 计算 | `xp = (int)(xp * (1+bonus))` |
| `buff_dur` | +5%/级 Buff 时长 | `combat_system.cpp:277,285` `_apply_impl` | 仅玩家 buff：`remaining = duration * (1+bonus)` |
| `skill_cd` | -2%/级 冷却 | `skill.cpp` 新局技能加成（`set_relic_bonus` 同层） | 作为额外 cd 加成一次性传入 |
| `build_speed` | +5%/级 构筑速度 | `build_score.cpp:15` `calculate_build` 返回前 | 每个 tag 分数 `*(1+bonus)` |
| `crit_bonus` | +1.5%/级 暴击率 | `weapon_executor.cpp:67` crit_chance | `crit_chance += bonus` |

> `buff_dur` 的 `_apply_impl` 同时服务玩家与怪物，必须按目标区分（怪物不享受局外加成），由调用方传入系数或仅玩家路径读取。

### 5.4 builder 审查后的 4 个决定（设计方裁量，用户在批准时可否决）

**① sim 不应用局外加成。** `permanent_bonus()` 在 `MetaSystem::g_readonly`（sim/自动化）时返回 0。
理由：golden 基线跑真实二进制并读取本地 `saves/meta_save.json`；若应用加成，基线将依赖机器上的购买记录，
任何人买一个天赋都会静默破坏 GOLDEN-001。真实游戏不受影响，仍完整应用。
⇒ 批次 4 的 golden 基线**不应漂移**；若漂移说明有回归，而不是重采。

**② 继续游戏 = 同一局，购买不生效。** 为保证"统一下一局生效"，每次 run 在开始时拍下节点等级快照
（运行时 `int _meta_snapshot[10]`），并随 run 存档新增一行 `mnl:`（逗号分隔）。
所有 10 个消费点统一走 `GameScene` 的 `meta_bonus(id)`：有快照用它，无快照（旧档）回退当前值。
旧档缺省兼容，不升存档版本号。

**③ 整数属性避免"截断成 0 效果"。**
- `atk_bonus` 走现有 float 路径 `combat.modifiers["atk_pct"]`（`get_effective_attack` 已是浮点乘算），不被 int 截断。
- `hp_bonus` 用四舍五入。
- `exp_bonus` / `gold_start` / `potion_start` / `relic_bonus` / `crit_bonus` 在最终计算处取整或直接以 float 参与。
- `build_speed` **不改 `BuildScore` 的 int 存储**（会波及 identify/progress/relic 推荐/AI/渲染全链路）：
  改为在"构筑确认"判定处按 `effective = progress * (1 + bonus)` 与阈值比较；`identify()` 语义不变。
  契约测试必须断言"lv5 比 lv0 更早确认 Build"，而不只是数值不同。

**④ `buff_dur` 只延长增益 buff。** 负面 buff（poison/burn/slow/stun/freeze/fear/curse/blind/bleed/frostbite/electrified 等）
不得被延长，否则天赋变成陷阱。用增益白名单实现，测试锁定"中毒/眩晕时长不随天赋变化"。

### 5.5 天赋树界面（新场景 `MetaTreeScene`）

- **独立场景**，`Node` 子类，风格与 `DeathScene`/`TitleScene` 一致（centered_text、键盘导航）。
- **布局**：标题 "META PROGRESSION" + 余额 "SOUL FRAGMENTS: N" + 分组列表。
  - 分组 A「基础强化」：生命力、攻击、初始金币、初始药水
  - 分组 B「战斗与成长」：圣物掉率、经验、Buff 时长、技能冷却、构筑速度、暴击率
- **每行**：名称 · 等级 `Lv/MAX` · 描述 · 下一级费用（满级显示 MAX，余额不足显示红色）。
- **交互**：↑↓ 选择、Enter/确认 购买、Esc 返回标题。
- **入口**：
  1. 标题菜单新增一项 `{"M", "局外成长", "meta", ...}` → `MetaTreeScene`
  2. 死亡结算页显示当前余额，并提示"按 M 打开天赋树"；按 M 进入（`DeathScene::_input` 扩展），按确认仍回标题。
- **购买反馈**：成功时行内闪烁/提示"升级成功"，失败提示"碎片不足"或"已满级"。

---

## 六、实施顺序（严格按用户指定）

1. **批次 1 — 购买逻辑**：`node_cost` / `purchase_node` + 存档回滚 + 单元测试（原子性、满级、余额不足、存档往返）。
2. **批次 2 — 效果消费点**：10 个节点逐一接线 + 每点断言测试 + 防重复叠加测试。
3. **批次 3 — 购买界面**：`MetaTreeScene` + 标题入口 + 死亡入口 + 审图（截图）。
4. **批次 4 — 验证与基线**：契约测试、ctest、fn_length、validator、golden 基线重采（初始数值改变必然漂移）+ 归因。

---

## 七、存档安全

- 复用现有存档字段（`soul`、`nl:`），**不升版本号**。
- 旧档缺 `nl:` 时按 0 级读取（现有 `_parse_node_levels` 已如此）。
- 购买后立即 `save()`；失败回滚内存并保持磁盘不变。
- 契约测试：购买 → 重新 `load()` → 余额与等级与购买后一致。

---

## 八、验证计划

- **单元测试**（`tests/economy/` 或新建 `meta_progression_test.cpp`）：
  - 余额不足不扣钱不升级；满级不可买；成功购买扣费与升级同时发生。
  - 存档往返一致。
  - `permanent_bonus` 每节点数值与等级成正比。
- **消费点测试**：对纯函数（crit/build/exp 公式）直接断言；对初始化（hp/atk/gold/potion）构造新局后断言。
- **防重复叠加**：同一局内多次调用读取函数不改变玩家状态。
- **常规**：ctest 全绿、fn_length 0 超规、validator 0 错 0 警。
- **基线**：golden 固定种子结果会因初始数值变化而漂移，按既有流程重采并写归因。
- **审图**：`--meta-preview`（如需要）或直接截图天赋树界面。

---

## 九、留给 builder 的决定

- `MetaTreeScene` 的具体绘制拆分（保证 ≤40 行/函数）。
- `buff_dur` 的传递方式（新增带系数的 apply 重载 vs 玩家专用路径）。
- `skill_cd` 接入 `Skill` 的具体字段。
- 购买反馈的具体视觉（闪烁/文字提示）。
- 测试文件放置位置。

---

## 十、用户已定、不可改的决策（供 builder 核对）

1. 死亡结算 = 推荐入口，标题 = 永久入口，独立天赋树 = 购买场所。
2. 分组展示，不创造前置依赖。
3. 购买逻辑 → 消费点 → 界面 的顺序。
4. 原子购买、一次应用、下一局生效、存档一致。
5. 围绕现有数据接线，不重新设计架构。
