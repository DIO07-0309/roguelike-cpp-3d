# 技能进化机制对齐 — 设计文档

> 日期：2026-12-08 · 状态：**已实现（4 批落地，ctest 102/102）**
> 用户策略：**混合** —— 能用现有机制实现的按技能 id 定制；做不到的改文案。名字保留，总剧情不动。

---

## 一、现状与证据（已核对代码，非猜测）

22 个技能共享 11 个 `class_type`。进化分支写在**共享类**里，因此变体技能的进化文本与共享实现不符。

| 共享类 | 实际进化效果（代码） |
|---|---|
| `slash` | Lv1 范围×1.3 · Lv2 100% 施加 bleed · Lv3 Heavy 冲击波 (`skill.cpp:291-321`) |
| `fireball` | Lv1 半径×1.4 · Lv3 分裂 3 颗 (`skill.cpp:428-463,386-411`) · **Lv2 无** |
| `self_heal` | Lv1 回血×1.5 · Lv2 attack_up · Lv3 护盾 20% (`skill.cpp:495-519`) |
| `the_world` | Lv1 时停+20% (`combat_coordinator.cpp:43`) · Lv2 结束冲击波 (`game_scene.cpp:1148-1170`) · Lv3 移速+25% (`game_scene.cpp:1172-1174`) |
| `ice_nova` | Lv1 范围×1.3 · Lv3 Heavy 暴风雪 (`skill.cpp:602-638`) · **Lv2 无** |
| `chain_lightning` | Lv1 连锁+2 · Lv2 首目标眩晕 · Lv3 全目标 (`skill.cpp:639-674`) |
| `shadow_strike` | Lv1 shadow_veil · Lv2 背刺×1.5 (`skill.cpp:675-715`) |
| `blood_frenzy` | Lv1 流血+1 · Lv2 回血×2 · Lv3 击杀回满 (`skill.cpp:716-750`) |
| `summon_spirit` | Lv1 强化 · Lv2 双灵 · Lv3 三只 (`skill.cpp:751-781`) |

**完全一致**：`slash`、`self_heal`、`the_world`、`blood_frenzy`。

---

## 二、目标 / 非目标 / 反目标

### 目标
1. 每个有进化承诺的技能，文案与实际效果一致。
2. 优先用现有机制实现；不可实现的改文案。
3. 不新增技能系统、不改技能名字、不动总剧情。

### 非目标
- 不实现"影分身实体""不死状态""持续光环""受击反制"等需要新子系统的效果。
- 不改 11 个共享类的基础（非进化）行为。

### 反目标
- 进化了但完全没效果。
- 文案写着只有"改文案"才能解释的效果。
- 改共享类导致其它变体回归。

---

## 三、逐技能方案

> 「实现」= 在共享类里按 `_skill_id` 分支或用现有 buff/伤害机制完成；「改文案」= 明确做不到，把 desc 改成共享实际。

### A. 基础技能补齐

| 技能 | 进化 | 处理 |
|---|---|---|
| `fireball` | Lv2「燃烧地面3秒DOT」 | **实现**：命中目标施加 `burn` 2 层（现有 buff，近似地面 DOT） |
| `ice_nova` | Lv2「冻结状态下额外伤害」 | **实现**：对已冻结目标伤害 ×1.5 |
| `chain_lightning` | Lv2「眩晕概率+15%」 | **改文案**：实际为「首目标必定眩晕」（比文案强，不削弱现有手感） |
| `summon_spirit` | Lv3「死亡爆炸」 | **改文案**：召唤物无死亡钩子，改为「召唤3只英灵」 |

### B. 变体（共享类不同，按 id 定制）

| 技能 | 共享类 | 进化承诺 | 处理 |
|---|---|---|---|
| `blood_slash` | slash | Lv1 Bleed+1 / Lv2 流血目标+50% / Lv3 击杀流血回5% | **全部实现**（id 分支） |
| `frost_edge` | slash | Lv1 冰霜范围 / Lv2 Freeze+100% / Lv3 击杀冻结→冰爆 | Lv1 **改文案**「范围+30%并减速」；Lv2 **实现** 25% 冻结；Lv3 **实现** 击杀冻结目标 AOE |
| `shadow_slice` | shadow_strike | Lv1 满血+60% / Lv2 攻击后隐身 / Lv3 20%以下即死 | **全部实现**（非 Boss 豁免即死） |
| `meteor` | fireball | Lv1 范围+50% / Lv2 地面燃烧6秒 / Lv3 中心3倍 | Lv1 **实现**（id 定制 1.5）；Lv2 **实现** burn 3 层；Lv3 **实现** 最近目标 ×3 |
| `blood_pact` | self_heal | Lv1 消耗HP+30%回复 / Lv2 ATK+3层 / Lv3 3秒不死 | Lv1/Lv2 **实现**；Lv3 **改文案**「回复后获得护盾」 |
| `blizzard_ward` | self_heal | Lv1 +30%防御 / Lv2 被击冻结 / Lv3 极寒光环 | Lv1 **实现**（defense_up）；Lv2/Lv3 **改文案**「获得冰霜护甲/回复后护盾」 |
| `shadow_walk` | the_world | 停止隐身 / 隐身攻击×2.5 / 影分身 | **全部改文案**以 the_world 实际为准（时长/冲击波/移速） |
| `lightning_dash` | the_world | 移速+40% / 穿敌电击 / 无敌+全屏雷 | **全部改文案**以 the_world 实际为准 |

---

## 四、实施顺序（4 批）

1. **批次 1**：基础补齐（fireball Lv2、ice_nova Lv2）+ 文案（chain_lightning、summon_spirit Lv3）。
2. **批次 2**：`blood_slash` + `frost_edge`。
3. **批次 3**：`shadow_slice` + `meteor`。
4. **批次 4**：`blood_pact` + `blizzard_ward` + `shadow_walk`/`lightning_dash` 文案 + 全量验证与基线。

每批：构建 → 契约测试 → fn_length → ctest → 提交。JSON 改动后跑 validator。

---

## 五、实现原则

- 共享类里用 `_skill_id` 分支；每批只动对应分支，不改其它路径。
- 伤害类进化在既有伤害函数处叠加倍率；buff 类进化用 `apply_buff` 现有 buff。
- 随机（如 25% 冻结）走 gameplay `rng()`，与现有技能一致。
- 即死对 Boss/精英豁免（复用圣物处决的豁免惯例）。
- 文案改动只改 `desc`，不改 `name`。

---

## 六、验证

- 每个技能一条 gtest：加载 `skills.json`，构造对应技能，断言进化效果（伤害倍率/buff 存在/文案不含不可实现词）。
- `world_validator.py` 0/0。
- ctest 全绿、fn_length 0 超规。
- 若影响固定种子结果，重采 golden 基线并写归因。

---

## 七、用户已定决策

1. 混合策略：能实现就实现，做不到改文案。
2. 技能名字保留，不动总剧情。
