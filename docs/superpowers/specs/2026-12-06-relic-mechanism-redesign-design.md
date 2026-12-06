# 圣物机制重设计 — 设计文档

> 日期：2026-12-06 · 状态：**等待用户批准（尚未实现）**
> 用户目标：**圣物描述与战斗里真正发生的事一致**；触发时看得见、读得到；强度是"多一次容错"而非"这把稳了"。

---

## 一、意图与 why

用户原话：捡到有复活能力的圣物后"毫无作用，该死还是死了"。这不是数值弱，是**信任被破坏**——玩家把一局希望压在描述上，结果描述是空的。更糟的是它污染后续判断：再捡到任何写着强效果的圣物，第一反应是"这个是不是也只有名字"。

对账确认了根因，且范围比"31 个空壳"更大：
- 60 个圣物中 28 个有真实执行路径；
- 31 个完全空壳（仅获得演出，带 `future.status=planned`）；
- 1 个（`blood_pool`）只存在于渲染字符串里；
- 另有一批"半兑现"（承诺未实现）和"兑现反了"（效果作用对象错误）——后者比空壳更伤。

**核心命题**：描述即契约。玩家拿在手上时相信的那句话，战斗里必须真的发生。

---

## 二、现状对账（关键证据）

### 2.1 触发器：声明 ≠ 执行

`src/game/systems/relic_effect.h:4-23` 声明 7 个触发器，实际只有 4 个有执行路径：

| 触发器 | JSON 解析 | 执行路径 | 调用点 |
|---|---|---|---|
| `PASSIVE` | ✅ `combat_system.cpp:571` | ✅ `relic_effect_processor.cpp:123-162` | `player.cpp:402,414`、`reward_manager.cpp:29` |
| `ON_HIT` | ✅ | ✅ `relic_effect_processor.cpp:86-100`（仅 ADD_BUFF） | `weapon_executor.cpp:161` |
| `ON_KILL` | ✅ | ✅ `relic_effect_processor.cpp:20-74` | `game_scene_combat.cpp:228` |
| `ON_FLOOR_ENTER` | ✅ | ✅ `relic_effect_processor.cpp:37-50,76-82` | `game_scene.cpp:664` |
| `PRE_DAMAGE` | ✅ | ⚠️ 有代码但**作用对象反了**：`relic_effect_processor.cpp:110-115` 减 `DamageContext.final_damage`，唯一调用点 `weapon_executor.cpp:154` 构造的是玩家→怪的出伤，实际变成"10% 概率把自己的伤害减半" |
| `ON_HURT` | ✅ 解析 | ❌ 无处理分支、无调用点 | — |
| `ON_SKILL_CAST` | ❌ 解析器不认识（保持 PASSIVE） | ❌ | — |
| `ON_DEATH` | ❌ 解析器不认识 | ❌ | — |

效果类型同样有死声明：`RESET_COOLDOWNS` / `SPAWN_PROJECTILE` 解析器不认识、处理器无分支；`NEAREST_ENEMY` 目标从未被读取。

### 2.2 死亡链路零圣物介入

- `combat_stats.cpp:8-25`：`take_damage` → `hp<=0` → `is_alive=false`（唯一判断）
- `game_scene.cpp:1144-1177`：`_handle_player_death` 直接存镜像记忆 → 死亡场景，**零 `player_has_relic`、零 `RelicEffectProcessor`**
- 全仓唯一 `is_alive=true` 是 `combat_coordinator.cpp:69`（时停回滚怪物 HP），与玩家无关
- 唯一无敌是 Boss 领域：`boss_system_director.cpp:495` / `combat_stats.cpp:12`

四个保命圣物 `phoenix_rebirth` / `god_hand` / `phoenix_feather` / `unyielding` 的描述全部承诺死亡拦截，但整条死亡路径没有任何一行读它们。

### 2.3 最误导玩家的（按强度排序）

| id | 文案承诺 | 实际 |
|---|---|---|
| `phoenix_rebirth` | 复活+3秒无敌（每局1次） | 无 |
| `god_hand` | 首次死亡复活满血（每局1次） | 无 |
| `phoenix_feather` | 保留1HP+恢复30%生命（每局1次） | 无 |
| `unyielding` | 致死伤害保留1HP（每层3次） | 无 |
| `tiny_shield` | 受击10%概率减伤50% | 减的是玩家自己的输出 |
| `blood_pool` | 击杀流血目标回10%最大生命 | 只有渲染字符串 |
| `infinity_orb` | 所有技能等级+1 | 只加 ATK/移速/HP |
| `soul_lantern` | 进层获得攻击强化+护盾 | 只有攻击强化+回10HP，无护盾 |
| `dragon_heart` | 攻击+15%、防御+8 | 攻击只有+10%，无防御 |
| `frozen_heart` | 25% 概率附带冻伤 | 施加的是 slow，不是 frostbite |

### 2.4 获得演出为什么造成"生效了"的错觉

`relic_acquisition_vfx.cpp` 只读 `recipe`/`accent`/`label`（`:48-58`），从不读 `future`；`RELIC_GAIN` 下游只有统计和按数量升级普攻（`gameplay_system_director.cpp:50-55`、`attack_evolution.cpp:13-19`）。所以玩家看到华丽特效、HUD 提示、收藏进度、普攻进化——全在演出层，玩法零回调。

---

## 三、目标 / 非目标 / 反目标

### 目标
1. **全部 60 个圣物的描述与实际效果一致**——31 个空壳补真机制，半兑现/兑现反的修正。
2. **强度克制**：容错而非稳赢。用户明确"多一次容错"，复活类不写满血+长无敌。
3. **触发可感知**：明显特效 + 字幕提醒；高光时刻（复活/保命）加特写 + 强屏震 + 顿帧。
4. **sim 与真实游戏同一套逻辑**（用户明确），golden 基线重采并写归因。
5. 文案只微调效果描述，不动圣物名字、世界观、总剧情。

### 非目标
- 不新增圣物数量（仍是 60）。
- 不改圣物名字、lore、结局条件、Boss 叙事。
- 不做新剧情、不碰 2D 遗留绘制路径（版本策略：本仓库 3D）。
- 不引入新第三方库。

### 反目标（做了就算失败）
- 描述写着"复活/无敌/技能等级+1"，代码仍然没有执行路径。
- 效果只在后台数值生效，玩家在屏幕上看不到（只写日志）。
- 特效范围超出伤害判定范围（用户红线），或为差异化乱乘系数。
- sim 加门控导致平衡报告不再代表玩家实际玩的那一局。
- 破坏同种子可复现（GOLDEN-003）。

---

## 四、约束与用户已定决策

| 约束 | 来源 |
|---|---|
| 强度：容错 > 稳赢；复活低血+短减伤+每局一次 | 用户"多了一次容错" |
| 文案可微调数值语义，名字/世界观/总剧情不动 | 用户"稍加改动但不要影响游戏总剧情" |
| 31 个空壳 + 半兑现/错兑现一次性全修 | 用户"一次性全修" |
| 不沿用 `future.event` 计划名，重新设计更克制的机制 | 用户 |
| 可用 Blender MCP 重新建模、可重写特效 | 用户授权（按需，非必须） |
| 触发反馈：特效+字幕+高光特写+屏震 | 用户 |
| sim 不加门控，接受 golden 基线重采 | 用户 |
| 函数 ≤40 行、单一职责、组合优于继承、语义命名、改前影响分析、改后 Code Review、≤300 行/批次 | CLAUDE.md |
| 视觉 RNG 走 `visual_rng`，gameplay RNG 顺序固定 | 项目既有规范 |
| 特效范围 ≤ 伤害判定范围 | 用户红线 |

---

## 五、统一机制框架（架构决策）

### 5.1 数据驱动为主，硬编码为例外

`relics.json` 的 `effects` 字段扩充为统一格式；31 个空壳全部通过数据声明机制，不再逐个硬编码 ID：

```json
"effects": [
  { "trigger": "on_hurt", "effect": "damage_reduction", "chance": 0.10, "value": 0.50 },
  { "trigger": "on_death", "effect": "death_save", "hp_ratio": 0.35, "reduce": 0.50,
    "uses_per_run": 1, "cooldown": 0.0 }
]
```

现有 28 个有实现的圣物**保持原代码不动**（避免回归）；只修其中半兑现/错兑现的 10 个（第 6.7 节）。

**契约真源（builder 审查后的决定，属设计方裁量）**：不做全量迁移。`effects` 字段是 31 个空壳 + 10 个修正圣物的可执行真源；其余 18 个已正确硬编码的圣物不补 `effects`（避免硬编码与数据双重结算），契约测试对这 18 个采用显式白名单豁免，并由它们既有的行为测试覆盖。"描述即契约"通过白名单 + 数据驱动两部分共同保证，而不是强求 60 个都有 `effects`。

### 5.2 触发器执行点

| 触发器 | 执行点 | 说明 |
|---|---|---|
| `PASSIVE` | 获得圣物时（`player.cpp:402`、`reward_manager.cpp:29`） | 已有，支持 `physical_defense`/`magical_defense`/`max_hp`，扩展 `attack`/`defense`/`speed`/`skill_damage` |
| `ON_HIT` | `weapon_executor.cpp:161` | 已有，扩展 ADD_BUFF 之外支持 `add_dot`/`slow` |
| `ON_KILL` | `game_scene_combat.cpp:228` | 已有，扩展 `heal_percent_max_hp`、`summon` |
| `ON_FLOOR_ENTER` | `game_scene.cpp:664` | 已有，扩展 `add_shield`、`apply_invisibility`、`aura_poison` |
| `PRE_DAMAGE` | **修 `weapon_executor.cpp:154` 调用点**：改为玩家受伤路径（`Player::take_damage` / `combat_stats.cpp`），不再作用于出伤 | 修 `tiny_shield` 的方向错误 |
| `ON_HURT` | `Player::take_damage` 结算后 | 新增执行分支；用于低血获得 buff、受击回血等 |
| `ON_SKILL_CAST` | 技能释放处（`combat_coordinator.cpp:112` 附近） | 新增解析+执行；用于冷却返还 |
| `ON_DEATH` | **`combat_stats.cpp:24` 之前拦截**：若玩家持有 death_save 且次数未用尽，回血、加减伤、消耗次数、返回"未死亡" | 新增；这是四个保命圣物的根 |

**范围收敛（builder 审查后的决定，属设计方裁量）**：触发器只实现上表 8 个，不新增 `on_timer` / `on_shock` / `on_summon_death` / `on_timestop_end` 等需要新状态基础设施的触发器——它们会引入每圣物计时器、召唤物死亡事件、感电事件，扩大 sim 确定性风险。原设计里用到它们的圣物改为用已有触发器表达（见 §6 表中的改写）。

**`ON_DEATH` 拦截契约**：
- 只在 `hp <= 0` 且玩家是受击方时触发；
- 触发后 `hp = max(1, max_hp * hp_ratio)`、`is_alive` 保持 true；
- 消耗一次每局次数（存在 `Player` 实例字段，随新局重置）；
- 高光反馈：特写 + 强屏震 + 顿帧（见 5.4）；
- 若同时持有多个 death_save，按稀有度高的优先，只触发一个（避免叠加成无敌）。

### 5.3 新增通用资源

- **护盾 `shield`**：`buffs.json:8` 已有定义但没人用。在 `Player` 增加 `float shield_hp`，伤害先扣护盾再扣 HP；`ON_FLOOR_ENTER` 可施加，`PRE_DAMAGE` 可消耗。
- **隐身 `invisibility`**：新 buff（或复用 `shadow_veil`），怪物 AI 不主动锁定隐身玩家；攻击后解除。
- **召唤物**：复用 `skill.cpp:733-761` 的召唤技能实现，`ON_KILL`/`ON_FLOOR_ENTER` 可生成有限时长（15-20 秒）的友方。

### 5.4 反馈分级（用户明确要求"明显特效+字幕+特写/屏震"）

| 等级 | 适用 | 表现 |
|---|---|---|
| 常规 | 元素加成、冷却返还、击杀回血、小额护盾 | `spawn_label` 字幕 + 对应 VFX recipe + 轻屏震（≤3） |
| 高光 | 复活、致死拦截、隐身触发、大额护盾破 | 特写（复用 Boss Cinematic 的 zoom/focus 框架，轻量版）+ 强屏震（8-12）+ 顿帧（0.08-0.12s）+ 专属字幕 |
| 持续 | 低血面纱、光环中毒、召唤 | 状态图标 + 首次触发字幕 + 轻屏震 |

**复用现成出口**：`PresentationSystemDirector::spawn_label` / `trigger_shake` / `trigger_freeze` / `hit_flash`、`room_msg`、`_render_boss_cinematic_vignette`。新增 `spawn_relic_trigger(text, accent, severity)` 统一三档，避免各处重复实现。

**Blender MCP / 特效**：仅在现有 recipe 无法表达时使用（例如"凤凰复活"需要新模型或新配方）；默认优先复用 `vfx_recipes.json` 的 91 个现有配方。

### 5.5 sim / 确定性

- **不加 sim 门控**：新机制在真实游戏和 `--sim` 中同样生效（用户明确）。
- **RNG 纪律**：机制判定走 gameplay RNG（保持同种子可复现）；字幕/特效走 `visual_rng`。
- **基线重采**：批次完成后重采 `--sim 4 --sim-seed 4242 --sim-build none` 的 golden 值，像 P0 弩散布那样在测试里写归因注释。
- **不破坏 GOLDEN-003**：同 seed 两次运行必须逐字节一致；改完先跑 `SameSeedIsDeterministic`。

### 5.6 使用次数与存档（builder 审查后的决定，属设计方裁量）

"每局一次"的语义是**同一局内存档/读档不重置，开新局才重置**：
- `death_save` 的剩余次数写入 `SaveManager`（新增字段，缺省值 = 满次数，兼容旧档）。
- `unyielding` 的"每层重置"在 `enter_floor` 时补满。
- 不把次数放在纯内存字段——否则读档即可刷出新的保命机会，破坏"容错"的稀缺性。

### 5.7 隐身与"未察觉"（builder 审查后的决定，属设计方裁量）

不新增 per-monster 警觉/锁定状态机：`shadow_cloak` 施加的 invisibility buff 本身就是"未被锁定"的判定源；`assassin_mark` 用"目标处于未锁定状态（玩家隐身或未进入其视野）"作为 on_hit 的加成条件。这样 AI 决策链和 sim 行为不变，避免确定性风险。

---

## 六、逐圣物设计（统一强度尺度：容错而非稳赢）

> 说明：`新机制`列是设计意图；具体数值 builder 可在本表给定范围内微调，但**不得上调到"稳赢"级别**。`文案改写`只改 `desc` 的效果句，`name`/`lore` 不动。

### 6.1 复活 / 致死保命（4）— 高光反馈

| id | 旧文案（问题） | 新文案 | 新机制 |
|---|---|---|---|
| `phoenix_rebirth` | 死亡后原地复活(每局1次) 复活后3秒无敌 | 死亡时以 35% 最大生命复活，并获得吸收 50% 最大生命伤害的护盾，每局一次 | `on_death` death_save：hp_ratio=0.35，reduce=0.50，uses=1 |
| `god_hand` | 首次死亡时复活并恢复满血(每局1次) | 首次致死伤害保留 1 点生命，并获得吸收 40% 最大生命伤害的护盾，每局一次 | `on_death` death_save：hp=1，reduce=0.40，uses=1 |
| `phoenix_feather` | 死亡时保留1HP并恢复30%生命(每局1次) | 死亡时保留 1 点生命并恢复 20% 最大生命，获得吸收 30% 最大生命伤害的护盾，每局一次 | `on_death` death_save：hp=1 + heal 0.20，uses=1 |
| `unyielding` | 受到致死伤害→保留1HP(每层3次) | 每层前 2 次致死伤害保留 1 点生命 | `on_death` death_save：hp=1，uses=2，每层重置 |

四者差异化：复活量/减伤/次数不同，但都只给"一次机会"，不给满状态或长时间无敌。

### 6.2 护盾 / 减伤 / 防御（5）

| id | 新文案 | 新机制 |
|---|---|---|
| `bastion_shield` | 每进入一层获得吸收 15% 最大生命伤害的护盾 | `on_floor_enter` add_shield：15% max_hp |
| `tiny_shield` | 受到攻击时 10% 概率减免 50% 伤害 | **修正现有 PRE_DAMAGE 的作用对象**：改为玩家受伤路径（见 5.2） |
| `iron_determination` | 防御 +10 | `passive` modify_stat physical_defense +10（builder 裁量：去掉动态层数修正，避免双重真源） |
| `soul_lantern` | 进入新楼层获得 1 层攻击强化和吸收 10% 最大生命伤害的护盾 | `on_floor_enter` 保留 attack_up，移除回 10HP 硬编码，补 add_shield（数据驱动，避免双重结算） |
| `night_veil` | 生命低于 30% 时获得暗影面纱，受到伤害 -20% | `on_hurt` 检测 hp<30% → 施加 shadow_veil buff；shadow_veil 在受伤回调中自带 20% 减伤 |

### 6.3 隐身 / 暗影（3）

| id | 新文案 | 新机制 |
|---|---|---|
| `shadow_cloak` | 每次进入楼层获得 3 秒暗影面纱，期间受到伤害 -20% | `on_floor_enter` add_buff shadow_veil（复用 buff，不新增 AI 警觉状态） |
| `assassin_mark` | 暗影面纱期间造成的伤害 +25% | `PRE_DAMAGE` damage_bonus，buff_id=shadow_veil（复用出伤钩子，不新增 AI 状态） |
| `night_veil` | 见 6.2 | — |

### 6.4 技能 / 冷却（5）

| id | 新文案 | 新机制 |
|---|---|---|
| `infinity_orb` | 主动技能伤害 +10% | `passive` modify_stat skill_damage +0.10（**移除"技能等级+1"承诺**，保留现有 ATK/移速/HP 加成或按平衡取舍） |
| `chaos_dice` | 施放技能时 20% 概率返还 30% 冷却 | `on_skill_cast` cooldown_refund：chance=0.20，ratio=0.30 |
| `magic_quill` | 技能冷却 -10% | `passive` cooldown_reduction 0.10（原 15% 降为克制版） |
| `chrono_stone` | 技能冷却 -8% | `passive` cooldown_reduction 0.08（原 12% 降为克制版） |
| `paradox_orb` | 使用时间系技能后，正在冷却的技能各返还 20% 冷却 | `on_skill_cast` cooldown_refund_all 0.20，仅 `time` 标签技能触发（复用已有触发器） |

### 6.5 元素：冰 / 雷 / 火 / 毒 / 流血（15）

| id | 新文案 | 新机制 |
|---|---|---|
| `absolute_zero` | 冰系攻击对冻结目标 8% 概率直接击杀（Boss/精英无效） | `on_hit` freeze_execute：chance=0.08，豁免 boss/elite（原 10%→8% 且加豁免） |
| `winter_crown` | 冻结持续时间 +30%，对冻结目标伤害 +15% | `passive` freeze_duration +0.30 + on_hit damage_bonus 0.15 |
| `glacier_shard` | 冰系技能伤害 +12% | `passive` ice_damage +0.12（原 20%→12%） |
| `frozen_crystal` | 攻击有 20% 概率附带 1 层减速 | `on_hit` add_buff slow 1 层，chance=0.20 |
| `storm_caller` | 雷电攻击命中时 12% 概率追加一道弱闪电（ATK×0.6） | `on_hit` chain_weak_bolt：chance=0.12（原"每10秒自动"改为命中触发，避免计时器状态） |
| `lightning_rod` | 雷电伤害 +15%，感电概率 +10% | `passive` lightning_damage +0.15 + shock_chance +0.10 |
| `divine_storm` | 攻击命中感电目标时 30% 概率连锁至 1 个附近敌人 | `on_hit` 检测目标感电状态 → chain 1 target，chance=0.30（原"所有敌人"改为 1 个） |
| `crimson_blade` | 流血伤害 +25% | `passive` bleed_damage +0.25（原 40%→25%） |
| `sacrificial_dagger` | 攻击消耗 2% 当前生命，额外施加 1 层流血 | `on_hit` hp_cost 0.02 + add_dot bleed 1 层 |
| `hemoplague` | 击杀流血目标时 30% 概率给附近 1 个敌人施加流血 | `on_kill` bleed_spread：chance=0.30，1 target |
| `ignition_ring` | 灼烧持续时间 +20%，层数上限 +1 | `passive` burn_duration +0.20 + burn_cap +1 |
| `inferno_core` | 火系击杀时 30% 概率产生小范围火焰新星 | `on_kill` fire_nova：chance=0.30，小范围（原 50%→30%） |
| `venom_vein` | 中毒每跳伤害 +1 | `passive` poison_tick +1（毒脉，与毒牙区分） |
| `plague_heart` | 进入楼层时，附近敌人获得 1 层中毒 | `on_floor_enter` aura_poison 1 层 |

### 6.6 召唤（3）

| id | 新文案 | 新机制 |
|---|---|---|
| `necromancer_tome` | 击杀敌人时 10% 概率召唤 1 只亡灵，持续 15 秒 | `on_kill` summon：chance=0.10，1 只，15s（原 15%→10%） |
| `soul_chain` | 召唤物攻击力 +15% | `passive` summon_attack +0.15（原 25%→15%） |
| `swarm_queen` | 召唤物数量 +1，召唤物伤害 +10% | `passive` summon_count +1 + summon_damage +0.10（移除召唤物死亡钩子） |
| `spirit_army` | 进入新楼层时召唤 2 只亡灵，持续 20 秒 | `on_floor_enter` summon 2，20s（原 3 只→2 只） |

### 6.7 半兑现 / 兑现反了的修正（10）

| id | 问题 | 修正 |
|---|---|---|
| `tiny_shield` | 减伤作用于玩家出伤 | 按 6.2 修作用对象 |
| `infinity_orb` | 承诺技能等级+1，未实现 | 按 6.4 改文案+实现 |
| `soul_lantern` | 承诺护盾，只给回血 | 按 6.2 补护盾 |
| `dragon_heart` | 承诺防御+8，未实现 | 补 defense+8，攻击数值对齐文案 +0.15（或文案改为 +10%，二选一由 builder 按平衡定，但必须一致） |
| `blood_pool` | 只有渲染字符串 | `on_kill` 检测目标有 bleed → heal 10% max_hp |
| `emerald_heart` | 文案"每5秒回3HP"，实际进层一次性回约24HP | 改为周期 5s/3HP 的真实 regen（优先）或文案改为"进层回复生命" |
| `healing_herb` | 文案"所有治疗效果+15%"，实际只影响祭坛/泉水 | 扩展治疗统一出口（击杀回血、药水、regen）或文案改为"祭坛/泉水治疗+15%" |
| `hunter_gloves` | 文案+10%，实际+8% | 数值对齐 +0.10 |
| `ancient_crown` | 文案攻击+8%，实际+6% | 数值对齐 +0.08 |
| `frozen_heart` | 文案"冻伤"，实际施加 slow | 改为 frostbite DOT（buffs.json:27 已定义）或文案改为"减速" |

> 数值对齐类（hunter_gloves/ancient_crown/dragon_heart）会让 sim 平衡漂移，按 5.5 重采基线。

---

## 七、文案改写原则

- 只改 `relics.json` 的 `desc` 效果句；`name` / `short_name` / `tags` / `param`（数值来源）不动。
- 不改任何与世界观、Boss、结局相关的字符串——这是用户红线。
- 改写范式：把绝对承诺改成有边界的承诺。例如：
  - "复活并恢复满血+3秒无敌" → "以 35% 生命复活，2 秒减伤 50%，每局一次"
  - "所有技能等级+1" → "主动技能伤害+10%"
  - "30% 概率连锁至所有敌人" → "30% 概率连锁至 1 个附近敌人"
- 每个改写需在文档第 6 节表中留痕，便于回归。

---

## 八、实施顺序（一次性全修，分 6 批提交）

> 每批 ≤300 行代码、函数 ≤40 行、含 Code Review 与验证。

1. **批次 1 — 框架 + 保命**：扩展 `effects` 解析、新增 `ON_DEATH`/`ON_HURT` 执行点、`death_save` 拦截、4 个复活圣物 + 反馈统一出口 `spawn_relic_trigger`。
2. **批次 2 — 护盾/减伤/隐身**：`shield` 资源、`PRE_DAMAGE` 修正、6.2/6.3 共 8 个圣物。
3. **批次 3 — 技能/冷却/元素**：`ON_SKILL_CAST`（时间系技能冷却返还）、6.4/6.5 共 20 个圣物。
4. **批次 4 — 召唤 + 半兑现修正**：6.6 共 4 个 + 6.7 共 10 个。
5. **批次 5 — 反馈打磨**：高光特写、字幕、屏震、顿帧；按需 Blender MCP 建模 / 新配方。
6. **批次 6 — 验证与基线**：契约测试、ctest、fn_length、validator、golden 基线重采 + 归因、审图。

每完成一个 Milestone 更新 README CHANGELOG；每批完成同步桌面测试包。

---

## 九、验证计划

- **契约测试**：每个触发器有执行路径（`ON_DEATH` 拦截可在单测中构造致死伤害验证）；41 个数据驱动圣物（31 空壳 + 10 修正）的描述与 `effects` 字段一致，18 个已正确硬编码圣物走显式白名单豁免 + 既有行为测试（见 §5.1）。
- **确定性**：GOLDEN-003 同 seed 两次运行逐字节一致；golden 基线重采并写归因。
- **常规**：ctest 全绿、fn_length 0 超规、validator 0 错 0 警。
- **视觉**：`--combo-preview` 风格 debug hook 或新 `--relic-preview` 抓高光触发截图审图；确认字幕可读、特效范围不超判定。
- **人工**：实机死一次确认凤凰类真的触发；进层确认护盾/隐身可见。

---

## 十、留给 builder 的决定（不需要回来问用户）

- 具体文件/函数拆分方式（保持 ≤40 行、单一职责即可）。
- 第 6 节表格给定范围内的具体数值微调（不得上调到"稳赢"级）。
- 用现有 VFX recipe 还是新建（默认复用；不够再考虑 Blender MCP）。
- `dragon_heart` 攻击数值对齐方式（改代码到 +15% 或改文案到 +10%，保持一致即可）。
- 特写动画的具体实现（复用 Boss Cinematic 轻量版或新状态机），不与 BOSS_INTRO/BOSS_CINEMATIC 冲突。

---

## 十一、用户已定、不可改的决策（供 builder 核对）

1. 强度是"多一次容错"，不是"这把稳了"。
2. 31 个空壳 + 半兑现/错兑现一次性全修，不沿用 `future.event`。
3. 文案可微调数值语义，但名字/世界观/总剧情不动。
4. 触发反馈：明显特效 + 字幕 + 高光特写/屏震。
5. sim 不加门控，与真实游戏同逻辑，接受 golden 基线重采。
6. Blender MCP / 特效重写授权，但按需。
