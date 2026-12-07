# 武器节奏字段接线（windup / hit_frame / cancel_window）— 设计文档

> 日期：2026-12-07 · 状态：**已实现（三批落地，ctest 100/100）**
> 用户目标：让 `weapons.json` 里 21 把武器的出手节奏真正分化 —— 轻武器快、重武器有可感知前摇。

---

## 一、意图与 why

`AttackStageDef` 已有 `windup` / `hit_frame` / `cancel_window`，JSON 也逐一填了有性格的值
（匕首 windup 0.02~0.05、剑 0.05~0.2、三段重击最高 0.25；命中帧 0.07~0.3；可取消窗口 10%~70%），
但 `WeaponRuntime::start_attack` 只消费 `recovery`，并注释"windup + hit_frame deferred to animation layer"。
结果 21 把武器除了伤害/范围外，**出手时机完全相同**。

用户已拍板：**真实时序，伤害在 hit_frame 结算**。

---

## 二、现状与证据

| 点 | 现状 | 位置 |
|---|---|---|
| 解析 | 三字段已解析进 `AttackStageDef` | `src/data/weapon_defs.cpp:26-28` |
| 使用 | `start_attack` 只用 `stage.recovery` | `src/game/systems/weapon_component.cpp:34-38` |
| 消费方 | 全仓无其它读取（除 Boss 自己的 windup） | grep `windup|hit_frame|cancel_window` |
| 结算 | 按键当帧 `WeaponExecutor::execute` → 立即命中 | `src/game/player_controller.cpp:754-758` |
| 冷却 | `can_act()` = `recovery_timer <= 0` | `src/game/systems/weapon_component.cpp:51-53` |
| 动画 | `_swing_start` 固定 0.35s 挥砍，与 stage 无关 | `src/game/entities/player.cpp:225-227` |

---

## 三、目标 / 非目标 / 反目标

### 目标
1. `hit_frame` 决定伤害结算时刻（从按下起算）。
2. `windup` 决定起手阶段：起手动画/音效在此阶段，期间不可再次攻击。
3. `cancel_window` 决定 recovery 后段可取消的比例，允许提前连段。
4. 总节奏尽量接近现状：**recovery 仍从按下起算**，不额外加长"按下→可再动"的总时长。
5. 快照按下瞬间的朝向，避免"按下朝左、命中朝右"。

### 非目标
- 不重写挥砍动画时长（`_swing_start` 的 0.35s 先不动；动画对齐留作后续）。
- 不新增武器字段、不改 JSON 数值。
- 不改元素/暴击/圣物等结算内部逻辑。

### 反目标（做了就算失败）
- 同一次攻击结算两次。
- 攻击在 hit_frame 前被死亡/换层打断后永久卡住 `is_attacking`。
- 按下后立即出伤（等于没接线）。
- 取消窗口让玩家可以无冷却连点。
- 破坏确定性（同种子结果可复现）。

---

## 四、约束与用户已定决策

| 决策 | 来源 |
|---|---|
| 真实时序：伤害在 hit_frame 结算 | 用户（本轮拍板） |
| recovery 从按下起算，总节奏不大改 | 设计方裁量，待批准 |
| 朝向快照 | 设计方裁量，待批准 |
| 函数 ≤40 行、单一职责、改前影响分析、改后 Code Review、每批 ≤300 行 | CLAUDE.md |

---

## 五、时序模型

一次攻击按下：

```
t=0            按下: can_attack 通过
               ├─ 快照 stage 索引 / 朝向
               ├─ start_attack(stage): is_attacking=true, recovery_timer=recovery
               ├─ pending_hit_timer = hit_frame      (不再立即结算伤害)
               ├─ 起手音效 + 挥砍动画 (_swing_start)
               └─ 不推进 combo (finalize 在命中时做)
t=windup       起手结束 (表现层; 不影响结算时刻)
t=hit_frame    ├─ 执行 WeaponExecutor::execute (force: 跳过 ready 检查)
               ├─ 命中判定/伤害/元素/暴击/特殊段 (与原逻辑完全一致)
               ├─ finalize: 推进 combo / 事件 / 命中音
               └─ hit_pending=false (一次性)
t=recovery     recovery_timer 归零 → is_attacking=false
t=recovery*(1-cancel_window)   之后 can_act 允许下一击 (取消窗口)
```

- `windup` 的可见作用：起手阶段标记（供动画/音效），并保证 `hit_frame >= windup` 的语义。
  若某段 `hit_frame < windup`（数据异常），结算时刻取 `max(windup, hit_frame)`。
- `cancel_window`：`can_act` 改为
  `recovery_timer <= recovery_total * cancel_window`（后段可取消）。
  `cancel_window = 0` 表示必须等满 recovery。

> **自我审查补充（文档批准前）**
> ① recovery 不得被设置两次：现有 `_finalize_attack` 会调用 `execute_attack` 重设 recovery，
>    总节奏会变成 `hit_frame + recovery`。故把 `WeaponComponent::execute_attack` 拆为：
>    - `begin_attack(stage, game_time)`：按下时调用，设 `recovery_total/recovery_timer`、
>      `is_attacking`、`hit_pending`、`pending_hit_timer`、`last_attack_time`；
>    - `finish_attack(game_time)`：命中时调用，只推进 combo 与 `last_attack_time`，**不重设 recovery**。
>    延迟模式下 `_finalize_attack` 调 `finish_attack`；非延迟路径保持 `execute_attack` 兼容。
> ② `can_act` 只被 `can_attack` 消费，取消窗口会直接缩短攻击间隔（匕首 0.7×0.2s 后摇 → 约 3 倍 DPS）。
>    本设计按字段语义实现完整取消，并由 sim 重采后检查胜率；若胜率显著失控，按 CLAUDE.md 的平衡流程调参，
>    不擅自改 JSON 数值、也不静默退回"取消窗口无效"。

---

## 六、架构改动

### 6.1 WeaponRuntime / WeaponComponent

`WeaponRuntime` 新增（运行时状态，不序列化）：
```cpp
float pending_hit_timer = 0.0f;   // >0 = 待结算
bool  hit_pending = false;
float recovery_total = 0.0f;      // 本段 recovery 总时长 (取消窗口用)
Direction pending_dir = Direction::DOWN;
```
`WeaponComponent` 新增：
```cpp
bool has_pending_hit() const;
void consume_pending_hit();      // 一次性: 清 pending, 返回由调用方结算
Direction pending_hit_dir() const;
void cancel_pending_hit();       // 死亡/换层清理
```
`WeaponRuntime::tick` 递减 `pending_hit_timer`；`can_act()` 用取消窗口。

### 6.2 WeaponExecutor

`execute(...)` 增加默认参数：
```cpp
bool force = false            // 跳过 can_attack (延迟结算)
Direction dir_override = ...  // 快照朝向
```
内部把 `p->direction` 的读取替换为 `eff_dir`；`_player_origin` 用当前位置（身体移动是真实的）。

### 6.3 PlayerController

`_weapon_attack` 拆为：
- `_begin_weapon_attack(gs, p)`：can_attack → 快照 → start_attack → 动画/音效。
- `_resolve_pending_hit(gs, p)`：每帧在 tick 中检查 `has_pending_hit()` 且计时到 → `consume` → 调 `WeaponExecutor::execute(..., force=true, dir_override)` → 后续 `_record_attack_diag` / `_apply_post_hit` 与原流程一致。

> 注意：现有 `_weapon_attack` 里的 `p.combo.hit()`、震屏、VFX、`_apply_post_hit` 必须跟随**命中结算**而不是按下，否则"打空气也有命中反馈"。

### 6.4 清理

- 玩家死亡、`enter_floor`、换武器时 `cancel_pending_hit()`，避免卡 `is_attacking`。
- 时停中照常结算（沿用现有 pending_damage 语义）。

---

## 七、sim / 确定性

- 每次攻击延迟 hit_frame（0.02~0.3s），sim 固定种子结果**必然漂移**；按既有流程重采基线并写归因。
- 不新增随机：时序完全由 stage 数据决定。
- GOLDEN-002/003 必须 PASS。

---

## 八、实施顺序（3 批）

1. **批次 1 — 运行时状态**：`WeaponRuntime` 字段、tick、取消窗口、`WeaponComponent` 查询/消费/清理 + 单元测试（窗口边界、一次性消费、can_act 提前）。
2. **批次 2 — 延迟结算**：`WeaponExecutor::execute` 的 force/dir 参数、`PlayerController` 拆分与 tick 驱动、清理点 + 集成断言（命中只一次、无目标也推进 combo、死亡不卡）。
3. **批次 3 — 基线与手感**：重采 golden 基线 + 归因、全量验证、实机手感验收清单。

---

## 九、验证计划

- **单元测试**：
  - `cancel_window=0` 时 `can_act` 只在 recovery 结束后 true；`=0.7` 时在后段提前 true。
  - pending 只消费一次（连续两次 `consume` 第二次为 false）。
  - `hit_frame < windup` 时用 windup。
- **集成断言**：
  - 按下当帧不产生伤害飘字/命中结果。
  - hit_frame 后产生且仅一次。
  - 空挥（无目标）仍推进 combo/事件。
  - 死亡/换层清理 pending，不残留 `is_attacking`。
- **常规**：ctest 全绿、fn_length 0 超规、validator 0 错 0 警。
- **基线**：golden 重采 + 归因注释。
- **人工**：匕首 vs 剑 vs 三段重击的出手节奏差异；实机确认无"连点丢刀"。

---

## 十、留给 builder 的决定

- `pending_hit_timer` 与 `hit_frame` 的具体倒计时写法（在 `WeaponRuntime::tick` 还是 `PlayerController`）。
- `execute` 新参数的默认值写法，避免影响其它调用点。
- 动画/音效起手与命中音的具体拆分。
- 测试文件放置（`tests/weapon/`）。

---

## 十一、用户已定、不可改的决策

1. **真实时序：伤害在 hit_frame 结算**，不是只做表现层。
2. 不新增字段、不改 JSON 数值。
3. 不破坏确定性；接受基线重采。
