#pragma once
#include <memory>
#include <vector>
#include <utility>
#include <string>
#include <unordered_map>
#include <map>
#include <cstdint>
#include "config.h"      // Batch 1 (D4): FOV_RADIUS_DEFAULT
#include "node.h"
#include "player.h"
#include "monster.h"
#include "game/animation/avatar_director.h"   // G12-6: 骨骼形象懒建 + 驱动 (玩家/怪物/白名单)

// G8.1: AI agent forward declarations (global scope)
class DecisionAgent;
class BTAgent;
class PlayerAvatar;   // A5: 渲染路径懒建, 仅前向声明
struct FloorConfig;   // G28: enter_floor 子步骤参数, 仅用指针
struct PlayerHabitProfile;   // G30-E: 镜像解析面板上下文, 仅用引用

namespace hd2d { struct SceneView; }   // G12-4: 3D 只读视图 (定义在 rendering3d/)
#include "item.h"
#include "npc_view.h"
#include "game_map.h"
#include "vfx_server.h"
#include "game_renderer.h"
#include "interaction_handler.h"
#include "floor_manager.h"
#include "combat_coordinator.h"
#include "object_pool.h"
#include "build_score.h"
#include "game/director/theme_preview.h"   // G41: 流派主题预览
#include "event_system.h"
#include "floor_narrative.h"
#include "npc_system.h"
#include "world_state.h"
#include "quest_manager.h"
#include "relationship_system.h"
#include "world_reaction.h"
#include "boss_narrative.h"
#include "growth_curve.h"
#include "combat_feel.h"
#include "flow_director.h"
#include "challenge_room.h"
#include "relic_progression.h"
#include "meta_progression.h"
#include "boss_evolution.h"
#include "boss_behavior.h"
#include "boss_command.h"
#include "arena_manager.h"
#include "boss_replay.h"
#include "minimap.h"
#include "room_manager.h"    // Batch 2C: Room Encounter
#include "boss_encounter.h"
#include "game/director/camera_director.h"
#include "boss_cinematic.h"
#include "boss_timeline.h"
#include "ending_director.h"
#include "boss_system_director.h"
#include "gameplay_system_director.h"
#include "presentation_system_director.h"
#include "game_flow_director.h"
#include "player_controller.h"
#include "scene/game_scene_input.h"
#include "scene/game_scene_combat.h"
#include "scene/game_scene_interaction.h"
#include "scene/game_scene_render_pass.h"   // G12-2: 全屏状态绘制 (元素选择/Boss介绍)
#include "world/ambient_layer.h"   // G11.2: 氛围层 (粒子+情绪 vignette)
#include "types/weapon_types.h"   // G30-H: _emit_*_vfx 参数 std::vector<WeaponAttackResult>

// ── G4.5: Replay ──
#include "core/replay/recorder.h"
#include "core/replay/player.h"

// ============================================================
// D4 Step2: EventPresentation — 事件演出系统
// ============================================================
enum class EventPhase { INACTIVE, ENTER, DESC, CHOICE, ANIM, REWARD, COMPLETE };

struct EventPresentation {
    bool     active = false;
    EventPhase phase = EventPhase::INACTIVE;
    EventType current = EventType::NONE;
    float timer = 0.0f;           // 阶段计时器
    float fade = 0.0f;            // 淡入淡出 0~1
    int  selected = 0;            // 选项索引
    int  option_count = 0;        // 选项数 (0=确认型, >0=选择型)
    std::string desc_text;        // 事件描述文字
    std::string reward_text;      // 奖励文字 (phase=REWARD时显示)
    std::string complete_text;    // 完成文字 (phase=COMPLETE时显示)
    Color  anim_color{255,200,50,255}; // 动画颜色
};

// F15.5 / G30-E: 镜像解析面板绘制上下文 — 共享竖向游标 + 复用缓冲 + 剖析结果
struct MirrorPanelCtx {
    const PlayerHabitProfile& profile;  // 行为剖析结果 (引用, 必须首位)
    float cx = 0, cy = 0;               // 面板中心
    float pw = 0, ph = 0;               // 面板宽高
    float ly = 0;                       // 竖向文本游标 (逐段下推)
    int  fav = -1;                      // 本命技能索引 (-1 = 无)
    const char* fav_name = nullptr;     // 本命技能名
    char buf[128] = {};                 // 复用文本缓冲 (snprintf 目标)
};

// ============================================================
// GameScene — 核心游戏场景（替代 game.py 的 PLAYING 状态）
// ============================================================
// FLOOR_SELECT/TUTORIAL/DEATH/VICTORY 已删除: 零引用, 同名功能由独立 Scene 类承担
enum class GameState { TITLE, PLAYING, BOSS_INTRO, BOSS_CINEMATIC };

// Batch 3I: WorldMode — 主地牢 / 挑战竞技场 切换
enum class WorldMode : uint8_t {
    DUNGEON,           // 正常地牢探索
    CHALLENGE_ARENA    // 挑战竞技场 (主地牢冻结)
};

// A6-T2: HitStop — 击杀顿帧
#include "game/systems/hit_stop.h"

struct RunResult;   // core/sim/sim_runner.h: G5.6 sim 结算结果

class GameScene : public Node {
    friend class GameFlowDirector;
    friend class PlayerController;
    friend class GameSceneInput;
    friend class GameSceneCombat;
    friend class GameSceneInteraction;
    friend class GameSceneRenderPass;
public:
    GameScene();
    ~GameScene();  // G8.1: defined in .cpp (needed for unique_ptr<DecisionAgent/BTAgent>)
    GameState state = GameState::TITLE;

    // Batch 2B: 接触开门回调 — 门开启后重算 FOV (由 PlayerController 在 R1 触发时调用)
    void on_door_opened();

    // Batch 2C: Room Encounter 通知 — 由 RoomManager 调用 (显示房间消息)
    void show_room_message(const char* msg);

    // G10.8-B4: 首次提示转发 (first_hint.h 使用; 简单转给 show_message)
    void show_hint(const char* msg, float duration = 4.5f);

    // M6-v2e: 氛围层只读视图 (3D 渲染层画粒子 billboard 用)
    const AmbientLayer& ambient_layer() const { return _ambient; }
    const PlayerAvatar* playerAvatar() const { return _avatars.player_avatar(); }

    // 核心数据
    std::unique_ptr<Player> player;
    std::shared_ptr<GameMap> game_map;
    std::vector<std::unique_ptr<Monster>> monsters;
    std::vector<DroppedItem> ground_items;

    int current_floor = 1;
    int max_unlocked_floor = 1;
    uint32_t _dungeon_seed = 0;   // B8: 当前楼层地牢种子

    // G10.1: Element select overlay
    bool element_select_active = false;
    int  element_select_cursor = 0;

    // 游戏状态
    bool inventory_open = false;
    int inventory_cursor = 0;
    bool stairs_active = false;
    std::pair<int,int> stairs_pos{0, 0};
    float game_time = 0.0f;

    // Batch 3H: Gamble Room UI state
    bool gamble_open = false;
    int  gamble_cursor = 0;
    std::string gamble_result_msg;
    float gamble_result_timer = 0.0f;

    // 时停
    float time_stop_remaining = 0.0f;
    // P1-C4-fix(UAF): 时停挂起伤害原存裸 Monster* — 时停中目标怪可被
    // cleanup/kill 路径 erase 释放, 结算时悬空指针 valid 检查被堆地址复用
    // 欺骗或直接丢伤害 (同 seed 双结局根因). 改存 instance_id, 结算时按 id
    // 在 monsters 中查找 — 天然防 UAF, 跨进程确定.
    std::vector<std::pair<uint64_t, int>> pending_damage;

    // M4.2: 镜像专属真冻结 — 玩家禁移动/攻击 (Echo 可行动, 计时在 Director::tick 递减)
    bool player_frozen_by_mirror() const { return _boss.mirror_freeze_active(); }

    // Boss
    std::string boss_intro_title, boss_intro_lore, boss_intro_skills;
    std::string boss_intro_visual;   // M5-C: BossDef visual_id → 立绘数据驱动
    Color boss_intro_color{200, 40, 40, 255};
    float boss_cinematic_timer = 0.0f;
    int boss_floor = 0;

    // 等待场景入树后播放 BGM
    std::string _pending_bgm;

    // VFX
    std::vector<Effect> active_effects;

    // D2: Unified projectiles (PLAYER + MONSTER + ENVIRONMENT)
    // G11: 索引槽位对象池 — acquire/release O(1), 免每帧 erase-remove 搬移
    Game::ObjectPool<Projectile> projectiles{512};

    // 信号
    Object::Signal<> on_floor_cleared;
    Object::Signal<int> on_player_leveled;

    // ── M6-HD2D: 3D 表现层只读访问器 (rendering3d 只读红线; 不暴露可变引用) ──
    std::vector<NpcView> npc_views() const;          // 未完成对话的在图 NPC
    SkeletonAvatar* npc_avatar(int npc_id) const;   // A6-S2 批次6: HD2D/2D 只读查骨骼
    const std::vector<DroppedItem>& dropped_items() const { return ground_items; }
    bool in_challenge_arena() const { return _world_mode == WorldMode::CHALLENGE_ARENA; }
    const BossSystemDirector& boss_ctrl() const { return _boss; }  // M6-v2b: 危险区只读

    // A6-T4: 摄像机语言访问器 (3D 渲染器只读)
    bool camera_def_loaded() const { return _camera_def_loaded; }
    bool sim_mode() const { return _sim_mode; }
    // G25-H 遗留收口: 表现层 gate 是否启用 (纯函数, 确定性可测)。
    // needs_camera=true (运镜/相机更新): !sim && camera_loaded;
    // needs_camera=false (HitStop/冻结 gate): !sim。
    static bool presentation_gate_allowed(bool sim_mode, bool camera_def_loaded,
                                          bool needs_camera) {
        if (sim_mode) return false;
        return !needs_camera || camera_def_loaded;
    }
    const CameraLanguageDirector& camera_director() const { return _camera_director; }

    // G12-4: 组装 3D 只读视图 —— hd2d 渲染器/scene_builder 从此不再依赖本类
    hd2d::SceneView hd2d_view() const;

    // 生命周期
    void _ready() override;
    void _process(double delta) override;
    void _render() override;

    // G30-H: _process 子步骤 (尾段 G12-G14, 纯结构搬运, 执行顺序零改动)
    void _tick_player_autonomy(float dt);
    void _tick_player_combat(float dt);
    void _tick_active_effects(float dt);   // G40: 特效生命周期唯一入口 (原两处逐字复制)
    void _accumulate_sim_diag();            // P3: 卡死诊断聚合 (纯值)
    void _tick_weapon_specials(float dt);
    void _emit_spear_vfx(const std::vector<WeaponAttackResult>& spec_results);
    void _emit_nunchaku_vfx(const std::vector<WeaponAttackResult>& spec_results);
    void _spawn_weapon_damage(const std::vector<WeaponAttackResult>& spec_results,
                              const std::vector<WeaponAttackResult>& proj_results);
    void _tick_enemy_projectiles(float dt);
    void _tick_world_ambience(float dt);

    // G30-I: _process 子步骤 (挑战室/竞技场/世界视图, 纯结构搬运, 执行顺序零改动)
    // _tick_challenge_arena 返回 true = 已进竞技场分支, 调度骨架据此短路 (等价原 return)
    void _tick_challenge_dungeon(float dt);
    void _tick_teleport_fade(float dt);
    bool _tick_challenge_arena(float dt);
    void _tick_arena_challenge(float dt);
    void _tick_arena_player(float dt);
    void _tick_arena_tail(float dt);
    void _tick_world_entities(float dt);
    void _tick_player_fov();
    void _tick_ambient_view(float dt);
    void _tick_boss_fov();

    // G30-J: _process 子步骤 (Buff/场地/时停/死亡, 纯结构搬运, 执行顺序零改动)
    // _handle_player_death 返回 true = 玩家已死亡, 调度骨架据此短路 (等价原 return)
    void _tick_buffs(float dt);
    void _tick_arena_environment(float dt);
    void _play_pending_bgm();
    void _tick_time_stop(float dt);
    void _tick_tw_speed_boost(float dt);
    bool _handle_player_death(float dt);
    bool _try_relic_death_save();  // P2: 保命圣物致死拦截 (成功返回 true 表示本帧不死)

    // G30-K: _process 子步骤 (头部守卫/时间/sim 注入/构筑, 纯结构搬运, 执行顺序零改动)
    // 三个 bool 子步骤返回 true = 已强制结算或门控拦截, 调度骨架据此短路 (等价原 return)
    bool _sim_wall_timeout_check();
    void _dump_wall_timeout_snapshot();  // P3-redesign: 帧超时现场快照 (拆函数守≤40行)
    bool _sim_stuck_gate();
    bool _tick_hit_stop_gates(float dt);
    void _advance_game_time(float dt);
    void _inject_sim_perception();
    void _account_sim_damage();
    void _log_unmarked_damage();
    void _detect_build_fusion();
    // G41: 流派主题预览 (--theme-preview) — 轮换流派拍预览图
    void _tick_theme_preview();
    void _stage_theme_preview_fx(BuildType bt, int index);
    ThemePreviewController _theme_preview;
    bool _theme_preview_closed = false;
    void _tick_portal_pulse(float dt);
    void _tick_presentation_tail(float dt);

    // 场景间通信
    void enter_floor(int floor, uint32_t seed = 0);
    // Batch 3I: 挑战竞技场往返 (场景级转换; G9.2 移至 public 以支持回归测试驱动)
    void enter_challenge_arena();
    void exit_challenge_arena();
    // G19: 换层激活移至 public — 回归测试需直接驱动「竞技场内禁止激活楼梯」
    void _activate_stairs();
    void new_game();
    // G30-D: new_game 子步骤 (99->11 行, 纯结构搬运, 执行顺序零改动)
    // _init_element_choice 返回 false = 首次元素选择停在标题, 调度骨架据此短路
    void _clear_cross_run_state();
    void _create_player_loadout();
    bool _init_element_choice();
    void _seed_sim_run();
    void _load_meta_and_apply_passives();
    // P2-meta: 本 run 的局外加成 (优先 run 快照; 旧档/无快照回退当前值)
    float meta_bonus(const char* id) const;
    void _snapshot_meta_levels();
    void _apply_meta_starting_bonuses();
    void _enter_start_floor();
    void _autostart_replay_record();
    void _init_sim_agents();
    // B13: Relic 不再跨层 (load_saved_game 不再接收 relics 参数)
    // G10.9-B2: unlocked_endings 参数移除 (账号级, 从 meta 恢复); 新增 play_time
    void load_saved_game(int floor, int max_floor, std::unique_ptr<Player> p,
                         uint32_t seed = 0,
                         const std::vector<bool>& special_triggered = {},
                         const std::vector<bool>& special_discovered = {},
                         const std::unordered_map<std::string, int>& rule_counters = {},
                         const std::unordered_map<int, int>& quest_states = {},
                         float play_time = 0.0f);

    // 输入 (override Node::_input)
    void _input(const InputMap& input) override;
    bool _handle_element_select(const InputMap& input);
    void _resume_after_element_select();
    void _tick_frame_clocks();

    // G9.2 (audit TEST-001): 生命周期回归测试访问器 — 仅测试/诊断用, 勿在业务逻辑中穿透
    ChallengeRoomController&       challenge_ctrl()       { return _challenge; }
    const ChallengeRoomController& challenge_ctrl() const { return _challenge; }
    RoomManager&       room_mgr()       { return _room_mgr; }
    const RoomManager& room_mgr() const { return _room_mgr; }
    WorldMode          world_mode() const { return _world_mode; }
    int                challenge_pity_streak() const { return _challenge_pity_streak; }

    // G9.3 (RNG-001): 屏震相机偏移计算 — 消耗独立 visual_rng, 严禁触碰 gameplay rng()。
    // _draw() 每帧调用; timer<=0 返回零偏移。static 纯函数以便确定性回归测试。
    static std::pair<float, float> shake_offset(float intensity, float timer);

    // ── M4e: 跨对局镜像记忆 (读档时由场景注入, spawn 自动恢复) ──
    void set_mirror_memory(const std::vector<float>& alpha,
                           const std::vector<float>& beta);
    std::vector<float> _mirror_mem_alpha;
    std::vector<float> _mirror_mem_beta;

    // ── G4.5: Replay ──
    void start_recording(uint32_t seed);
    void start_replay(const std::string& path);
    ReplayRecorder& recorder() { return _recorder; }
    ReplayPlayer&  replay_player() { return _replay_player; }

    static std::string g_record_path;   // --record <path>
    static std::string g_replay_path;   // --replay <path>
    static bool g_record_mode;
    static bool g_replay_mode;
    static bool g_sim_mode;             // G5.6: --sim mode
    static int  g_sim_runs;             // G5.6: number of sim runs
    static bool g_sim_all_builds;       // G7.4: --sim-all-builds mode
    static int  g_sim_build_type;       // G7.4: current build in all-builds rotation
    static std::string g_sim_ai_type;   // G8.1: "decision" or "bt"
    static int  g_rl_test_episodes;     // G8.4: --rl-test N
    static int  g_rl_train_episodes;    // G8.4: --rl-train N
    static int  g_rl_mirror_episodes;   // F15.4: --rl-mirror N
    static bool g_show_mirror_acc;      // 验收: F9 toggle MIRROR AI 调用链统计

private:
    // 战斗
    void _update_monsters(float dt);
    void _unstuck_wedged_monsters(double gt);   // Q3.2: 怪物脱卡 (贴墙钉子户软锁修复)
    bool _unstuck_track_pos(Monster* mon, int mt0, int mt1, double gt);
    bool _unstuck_should_engage(Monster* mon, int ptx, int pty, bool far_away, double gt);
    bool _unstuck_try_ring_place(Monster* mon, int mt0, int mt1, int ptx, int pty,
                                 int monster_room, bool far_away, double gt);
    void _unstuck_try_home_reset(Monster* mon, int monster_room, double gt);
    // 换层自动存档 (G1 Step7 rule_* / M1-D1 镜像记忆 / G10.9-B2 槽位化)
    std::unordered_map<std::string, int> _collect_rule_counters();
    void _export_mirror_memory();
    void _auto_save_floor_cleared(const std::vector<bool>& spr,
                                  const std::vector<bool>& spd);
    void _on_monster_killed(Monster* m);
    void _cleanup_dead_monsters();
    void _apply_pending_damage();
    // 收官: EXPLOSIVE_BARREL 可交互闭环 (攻击触发→倒计时→AOE 爆炸)
    void _try_trigger_barrel_near(const Rectangle& rect);
    void _explode_barrel(const ArenaObject& ao);
    // D4.6 Debug flags (按F键切换的面板) — moved to presentation
    // D6 Step3: Boss全子系统
    BossSystemDirector _boss;
    // D6 Step4: Gameplay全子系统 (Flow/Quest/Relationship/Story/Ending/Meta)
    GameplaySystemDirector _gameplay;
    // D6 Step5: Presentation全子系统 (Shake/Freeze/Damage/Msg/Intro/Overlays)
    PresentationSystemDirector _presentation;
    // D6 Step6: GameFlowDirector (生命周期状态机 + 场景切换)
    GameFlowDirector _flow;
    // D6 Step7: PlayerController (玩家输入/攻击/技能/移动/交互)
    PlayerController _player_ctrl;
    // G11.2: AmbientLayer — 群系氛围粒子 + AI 情绪 vignette (组合)
    AmbientLayer _ambient;
    float _kill_streak_timer = 0.0f;   // 击杀势头衰减计时

    // 楼层 (委托给 FloorManager)
    void _check_floor_transition();
    // M4b: Boss 房机制地形 (熔岩环带安全区)
    void _setup_boss_arena_terrain(const class DungeonGenerator& gen, int floor);
    float _lava_tick_timer = 0.0f;   // M4b: 熔岩灼烧 0.5s 节拍

    // G28: enter_floor 拆分 (255 行 god function → 调度骨架 + ≤40 行子步骤)
    // 子步骤按 enter_floor 原顺序调用, 执行顺序零改动
    void _reset_floor_play_state();
    void _reset_floor_subsystems();
    void _roll_floor_seed(uint32_t seed);
    void _ensure_rest_fountain(const FloorConfig* fcfg);
    void _setup_floor_visuals(int floor);
    void _place_player_at_entry(const std::vector<std::pair<int, int>>& rooms);
    void _spawn_boss_floor(int floor);
    void _spawn_normal_floor(int floor, const class DungeonGenerator& gen,
                             const std::vector<std::pair<int, int>>& rooms);
    void _setup_challenge_portal();
    void _spawn_floor_events(int floor, const FloorConfig* fcfg,
                             const std::vector<std::pair<int, int>>& rooms);
    void _advance_floor_progression(int floor, const FloorConfig* fcfg,
                                    const std::vector<std::pair<int, int>>& rooms);
    void _refresh_player_for_floor();
    void _setup_floor_intros(int floor, const FloorConfig* fcfg);
    void _announce_floor_enter(int floor, const FloorConfig* fcfg);

    // 特殊房间 (委托给 InteractionHandler)

    // Relic 面板
    bool _show_relic_panel = false;

    // Boss (B15: Phase2 + entrance + 击杀奖励增强)
    Monster* _get_boss() const;
    void _drop_boss_reward(Monster* boss);
    float _boss_entrance_timer = 0.0f;
    bool  _boss_phase2_shown = false;
    bool  _boss_entered = false;
    BossArenaState _boss_last_arena_state = BossArenaState::INTRO;  // F10.1

    // C1: 伤害数字 / 震屏 / 冻结 (moved to PresentationSystemDirector)

    // D3 Step3: The World 进化回调节 (E2 shockwave / E3 speed)
    int _tw_evo_level = 0;
    float _tw_speed_boost = 0.0f;

    // D3 Step4: Build Fusion — 构筑通知追踪 (moved to GameplaySystemDirector)

    // D4 Step2: 事件演出
    EventPresentation _event_ui;
    bool _is_event_running() const { return _event_ui.active; }
    void _start_event_presentation(EventType et);
    void _tick_event_ui(float dt);
    void _draw_event_ui(int sw, int sh);
    // G25-A: _process 尾段纯计时器衰减 (FlowDirector/房间消息/横幅/gamble/事件/对话/Quest/入场)
    void _tick_decay_timers(float dt);
    // G25-B: 旁白 + Story 世界事件 + FlowDirector 自动补救 (AUTO_* 四分支各自成方法)
    void _tick_random_narration(float dt);
    void _tick_story_world_event(float dt);
    void _tick_flow_auto_spawn();
    void _flow_auto_story();
    void _flow_auto_reward();
    void _flow_auto_patrol();
    void _flow_auto_elite();
    // G25-C: sim 单局超时守卫 (返回 true 则本帧强制结算并 return)
    bool _sim_timeout_forced(float game_time);
    void _log_sim_timeout_snapshot();
    // G25-D: 元素事件 VFX (EventBus 订阅 → 目标定位 → 按元素派发)
    void _process_element_events();
    void _emit_element_vfx(const GameEvent& ev);
    void _vfx_fire(const GameEvent& ev, VFXServer& vfx,
                   float px, float py, float tx, float ty, Monster* target);
    void _vfx_ice(const GameEvent& ev, VFXServer& vfx,
                  float px, float py, float tx, float ty, Monster* target);
    void _vfx_poison(const GameEvent& ev, VFXServer& vfx,
                     float px, float py, float tx, float ty, Monster* target);
    void _vfx_level_up(const GameEvent& ev, VFXServer& vfx, float px, float py);
    // G25-E: Boss 系统 tick (Phase2 提示 / LastStand / Behavior + Domain VFX)
    void _tick_boss_system(float dt);
    void _check_boss_phase2();
    void _check_boss_last_stand();
    void _tick_boss_behavior(float dt);
    void _domain_state_vfx();
    // G25-F: 敌方投射物 tick (墙体/木桶/玩家 三层碰撞)
    void _tick_enemy_projectile(Projectile& p, float dt);
    bool _enemy_projectile_hit_barrel(Projectile& p);
    void _enemy_projectile_hit_player(Projectile& p, float hit_radius);
    // G25-G: 场地道具 tick (木桶/图腾/毒池/尖刺)
    void _tick_arena_objects(float dt);
    void _tick_healing_totem(ArenaObject& ao, float ax, float ay,
                             float dist, float ascale, float dt);
    void _tick_spike(float px, float py, float ax, float ay, float dist, float ascale);
    // G25-H: 表现层 gate — Boss 登场运镜 + HitStop/镜头/冻结 三道停住门
    void _tick_boss_cinematic(float dt);
    void _begin_boss_battle();
    bool _hit_stop_gate(float dt);
    void _tick_camera_director(float dt);
    bool _presentation_frozen_gate(float dt);

    // D4 Step3: 楼层/章节叙事 — moved to PresentationSystemDirector

    // D4 Step4: NPC / Dialogue
    NPCState _npc_state[10];
    int     _npc_count = 0;
    int     _current_npc_index = -1;
    DialogueState _dialogue;
    bool _quest_log_open = false;
    // NPC 放置位置 (瓦片坐标)
    int    _npc_tile_x[10], _npc_tile_y[10];

    NPCState* _find_or_create_npc_state(int npc_id);
    void  _spawn_floor_npcs(int floor, const std::vector<std::pair<int,int>>& rooms);
    void  _start_dialogue(int npc_index);
    void  _update_dialogue(float dt);
    void  _draw_dialogue(int sw, int sh);
    void  _draw_quest_log(int sw, int sh);
    // F15.5: Mirror analysis panel
    void  _draw_mirror_analysis_panel(int sw, int sh);
    // G30-E: 镜像解析面板子步骤 (102->11 行, 纯结构搬运, 绘制顺序零改动)
    PlayerHabitProfile _mirror_analyze_profile();
    void _mirror_draw_frame(int sw, int sh, MirrorPanelCtx& c);
    void _mirror_draw_title(MirrorPanelCtx& c);
    void _mirror_draw_divider(MirrorPanelCtx& c);
    void _mirror_draw_profile_lines(MirrorPanelCtx& c);
    void _mirror_draw_receipt(MirrorPanelCtx& c);
    void _mirror_draw_stats(MirrorPanelCtx& c);
    void _mirror_draw_bottom(MirrorPanelCtx& c);
    GameSceneInput  _input_handler{*this};
    GameSceneCombat _combat{*this};
    GameSceneInteraction _interaction{*this};
    GameSceneRenderPass _render_pass{*this};
    GameRenderer _renderer;
    InteractionHandler _interact;

    // Phase 3: Minimap — 只读 GameMap，无第二套探索状态
    MinimapRenderer _minimap;
    bool _show_minimap = true;              // 默认显示，M 切换

    // Batch 2C: Room Encounter Manager
    RoomManager _room_mgr;
    // Batch 3F: Challenge Room Controller
    ChallengeRoomController _challenge;
    // B4-T9: 压轴保底计数 — 账号级, 由 MetaSystem 持久化 (进层载入/判定后回写)
    int _challenge_pity_streak = 0;

    // Batch 3I: WorldMode + Challenge Arena transition state
    WorldMode _world_mode = WorldMode::DUNGEON;
    float _saved_player_x = 0, _saved_player_y = 0;
    float _teleport_fade_timer = 0.0f;
    float _portal_pulse_timer = 0.0f;
    bool _portal_fade_in = false;
    bool is_save_blocked() const;

    // Batch 3I: Challenge choice UI
    bool challenge_choice_active = false;
    int challenge_choice_cursor = 0;

    // Batch 3I: Independent arena — saved dungeon state during arena
    std::shared_ptr<GameMap> _arena_map;
    std::vector<std::unique_ptr<Monster>> _arena_monsters;
    std::shared_ptr<GameMap> _saved_dungeon_map;
    std::vector<std::unique_ptr<Monster>> _saved_dungeon_monsters;
    std::vector<DroppedItem> _saved_dungeon_ground_items;
    int _return_portal_tx_arena = -1, _return_portal_ty_arena = -1;
    std::pair<int,int> _boss_last_known{-1,-1};  // Boss 最后已知可见位置（已发现才记录）
    void _setup_arena_map();   // Batch 3I: 15x15 竞技场建图 + 中央传送

    // 渲染辅助 (保留 GameScene 中的轻量级方法)
    void _draw_map();
    void _draw_entities();
    // G30-F: _draw_entities 子步骤 (128->13 行, 绘制顺序零改动)
    void _draw_monsters(int ptx, int pty);
    void _draw_monster(std::unique_ptr<Monster>& m, int ptx, int pty);
    void _draw_monster_weak_point(std::unique_ptr<Monster>& m);
    void _draw_monster_name_label(std::unique_ptr<Monster>& m, float mx, float my,
                                  bool label_visible);
    void _draw_monster_buff_overlay(std::unique_ptr<Monster>& m);
    void _draw_monster_boss_skills(std::unique_ptr<Monster>& m);
    void _draw_monster_protect_link(std::unique_ptr<Monster>& m);
    void _draw_player_entity();
    void _draw_npcs(int ptx, int pty);
    void _draw_npc_sprite(int i, float nx, float ny);
    void _draw_event_room_hint(int ptx, int pty);
    void _npc_avatars_tick();   // A6-S2 批次6: NPC 骨骼懒建+idle 驱动 (白名单取自 _avatars)
    void _draw_ground_items();
    void _draw_ground_item(const DroppedItem& d);

    // F15.5.1/M6-v2a: Echo 面板数据构建 (2D/3D 分支共用, 防 60 行复制)
    void _build_echo_panel_data(CharacterPanelData& out) const;
    void _fill_echo_buffs(CharacterPanelData& out) const;
    // v1.6-B1: 镜像记忆可视化 — "它眼中的你" (只读画像/在线统计)
    void _fill_mirror_learn_display(CharacterPanelData& out) const;
    // v1.6-B1.1: Mirror HUD overlay (顶部分析卡 reveal + 顶部观察卡常驻)
    void _render_mirror_hud_overlay(int sw, float game_time);
    // v1.6-B1: 镜像阶段晋升横幅状态 (观察→镜像→进化 醒目播报)
    int   _mirror_banner_phase = 0;
    float _mirror_banner_timer = 0.0f;

    // G30-G: _render 子步骤 (169->13 行, 纯结构搬运, 绘制顺序零改动)
    // 两个 bool 子步骤返回 true = 全屏接管, 调度骨架据此短路 (等价原 early return)
    bool _render_fullscreen_states(int sw, int sh);
    void _render_setup(int sw, int sh);
    void _apply_camera_offsets(float& ox, float& oy);
    bool _render_hd2d_frame(int sw, int sh, float ox, float oy);
    float _dash_fov_degrees() const;   // G39: 翻滚 FOV 拉伸量 (3D 速度感)
    void _render_world_layers(int sw, int sh);
    void _render_world_avatars();
    void _render_challenge_portals();
    void _render_projectiles();
    void _draw_projectile(const Projectile& p);
    void _draw_projectile_warning(float sx, float sy, const Projectile& p);
    void _draw_projectile_active(float sx, float sy, const Projectile& p, bool is_enemy);
    void _render_range_indicator();

    // M6-v2a: _render UI 尾段共用 (红屏/HUD/小地图/对话/冻结/演出; 2D/3D 同 UI)
    void _render_ui_tail(int sw, int sh);
    // G30-C: _render_ui_tail 子步骤 (391->21 行, 纯结构搬运, 绘制顺序零改动)
    void _render_ui_overlays(int sw, int sh);
    void _render_hud(int sw, int sh);
    void _render_minimap(int sw, int sh);
    void _collect_minimap_markers(MinimapInput& mm);
    void _collect_minimap_entity_markers(MinimapInput& mm);
    void _render_combo_stage(int sw, int sh);
    void _render_debug_overlay(int sw, int sh);
    void _render_optional_panels(int sw, int sh);
    void _render_mirror_acc_debug();
    void _render_growth_debug(int sw, int sh);
    void _render_flow_debug(int sw, int sh);
    void _render_boss_behavior_debug(int sw, int sh);
    void _render_boss_cmd_debug(int sw, int sh);
    void _render_boss_report_debug(int sw, int sh);
    void _render_chapter_intro(int sw, int sh);
    void _render_floor_intro(int sw, int sh);
    void _render_dialogue_quest_event(int sw, int sh);
    void _render_mirror_banner_and_freeze(int sw, int sh);
    void _render_boss_cinematic_entrance(int sw, int sh);
    void _render_boss_cinematic_vignette(int sw, int sh);
    void _render_relic_cinematic(int sw, int sh);  // P2b5: 高光圣物特写

    // M6-v2a: 3D 分支 UI 桥 (vignette + 完整 HUD 参数 + ui_tail)
    void _render_hd2d_ui_bridge(int sw, int sh);

    // M6-v2a: 3D 世界标签 (怪名/NPC名/E 气泡 → 屏幕空间投影)
    void _render_hd2d_world_labels();
    void _render_hd2d_monster_labels();
    void _render_hd2d_interact_hints();
    void _render_npc_interact_hints(int ptx, int pty);

    // C1/M6-v2b: 伤害飘字 (样式共用; 2D 相机偏移 / 3D 投影)
    void _render_damage_text(const PresentationSystemDirector::DamageFloat& df,
                             float sx, float sy);
    void _render_damage_floats_2d();
    void _render_damage_floats_3d();

    float _cam_x = 0, _cam_y = 0;

    // A6-T3: CameraLanguageDirector — 摄像机语言状态机 (Boss 战运镜 + 击杀顿帧)
    CameraLanguageDirector _camera_director;
    bool _camera_def_loaded = false;

    // A6-T2: HitStop — 击杀/重击时短暂暂停游戏逻辑 (wall clock, 独立于 PresentationSystem)
    HitStop _hit_stop;

    // G12-6: 骨骼形象懒建 + 驱动 (玩家/怪物/皮肤白名单) —— 与教程共用同一实现
    AvatarDirector _avatars;

    // A6-S2 批次6: NPC 骨骼缓存 (键 npc_id; 未入 map=未尝试, nullptr=失败已缓存)
    std::map<int, std::unique_ptr<SkeletonAvatar>> _npc_avatars;

    // Phase 1: FOV — 玩家跨 tile 时更新
    int _last_player_tile_x = -1;
    int _last_player_tile_y = -1;
    // Batch 1 (D4): FOV 半径可配置 — enter_floor 时按 FloorConfig::fov_radius 解析 (0→FOV_RADIUS_DEFAULT)
    int _fov_radius = FOV_RADIUS_DEFAULT;

    // ── G4.5: Replay ──
    ReplayRecorder _recorder;
    ReplayPlayer   _replay_player;
    bool _is_action_just_pressed(const InputMap& input, const char* name);
    void _tick_replay_hash();

    // ── G5.6/G7.4/G8.1: Sim AI (dual-agent support) ──
    std::unique_ptr<DecisionAgent> _sim_ai;
    std::unique_ptr<BTAgent> _sim_bt;
    bool _sim_mode = false;
    bool _use_bt_agent = false;        // G8.1: true = BT, false = DecisionAgent
    void _collect_sim_stats();
    // G5.6: _collect_sim_stats 子步骤 (纯搬运, 执行顺序零改动)
    void _fill_sim_run_result(RunResult& s);
    void _classify_sim_outcome(RunResult& s);
    void _fill_sim_build_snapshot(RunResult& s);
    void _collect_sim_behavior_metrics(RunResult& s);
    void _fill_sim_enemies_fought(RunResult& s);
    void _log_sim_action_counters();
    void _log_sim_move_branch_counters();
    void _dump_surviving_monsters();  // P6: 看门狗结算时 dump 存活怪状态
    void _log_sim_stuck_samples(const RunResult& s);
    std::vector<char> _sim_reach_from_player();
    void _dump_sim_reachability();
    void _reset_sim_diag_counters();
    void _reset_sim_run_state();
    // G27: 批次 sim 局间独立 — 每局新建 GameScene 走 change_scene 管线
    void _restart_sim_run();
    // v1.5.0-P0: sim goto-floor 玩家强度对标 (bot 裸装进深层被秒, 取证无意义)
    void _sim_goto_scale_player(int start_floor);
    int  _sim_wall_frames = 0;         // M2-E: 帧数兜底超时 (36000f=600s, 替代 GetTime 墙钟)
    bool _sim_wall_timeout = false;    // M2-A: 本局是否因帧数兜底结算
    bool _sim_game_timeout = false;    // M2-A: 本局是否因 900s 游戏时上限结算

    // Q3.2: sim 真实伤害统计 — HP 差值累计 (毒池/怪伤全计入, 替代 kills*10 估算)
    int _sim_hp_prev = -1;
    // M2-C: sim 行为指标 (逐帧累计, _collect_sim_stats 快照)
    int _sim_items_picked = 0;
    int _sim_combat_frames = 0;
    double _sim_dmg_taken = 0;
    double _sim_dmg_dealt = 0;
    double _sim_heal_total = 0;
    // Q3.9: 按稳定 instance_id 记账 (原 intptr_t 指针键: 跨进程堆地址不同 + 地址复用 → 假伤害/非确定性)
    std::map<uint64_t, int> _sim_mon_hp;

    // Q3.8: 怪物脱卡状态 — instance_id 键 (原指针键: 跨进程堆地址不同 + 地址复用 → 残留污染/非确定性)
    std::unordered_map<uint64_t, std::pair<int, int>> _unstuck_last_pos;
    std::unordered_map<uint64_t, double> _unstuck_since;
};

