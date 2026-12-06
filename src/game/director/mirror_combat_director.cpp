#include "mirror_combat_director.h"
#include "monster.h"
#include "player.h"
#include "boss.h"
#include "combat_system.h"
#include "ai/mirror/mirror_agent.h"
#include "ai/player_behavior/player_habit_profile.h"
#include "data/weapon_defs.h"   // M4.3: CROSSBOW 槽查询
#include "vfx_server.h"
#include "presentation_system_director.h"  // B5: 识别反馈 (屏震/闪屏)
#include "combat_feel.h"                   // B5: SHAKE_LIGHT
#include "core/logger.h"
#include "core/service_locator.h"        // G10.7-fix: 时停演出音效
#include "game/audio/audio_server.h"
#include <cmath>
#include <cstdio>

MirrorCombatDirector::MirrorCombatDirector() = default;

// ── M4.1: 战术状态名 (F9 HUD 用) ──
const char* MirrorCombatDirector::tactic_name() const {
    switch (_tactic) {
    case MirrorTactic::OPEN_RANGED:  return "远程消耗";
    case MirrorTactic::ENGAGE_MELEE: return "压进近战";
    case MirrorTactic::KITE:         return "拉扯";
    default:                         return "平衡";
    }
}

// M1: 适应播报 — 玩家可读的"它在学我"话术 (战术→反制文案)
static const char* _tactic_callout(MirrorTactic t, const PlayerHabitProfile& p) {
    switch (t) {
    case MirrorTactic::KITE:
        return "回响: 「你总在被打后反击 — 我不再硬拼」";
    case MirrorTactic::OPEN_RANGED:
        return p.face_enemy_rate > 0.7f
            ? "回响: 「你从不回头 — 那我就从远处收割」" : nullptr;
    case MirrorTactic::ENGAGE_MELEE:
        return p.predict_low_dodge
            ? "回响: 「你很少闪避 — 贴身就是死局」" : nullptr;
    default:
        return nullptr;
    }
}

// B5: 8s 周期前 4s 反制 / 后 4s 破绽 (纯函数, 便于单测)
bool MirrorCombatDirector::build_window_active(bool reacted, float timer) {
    if (!reacted) return false;
    return std::fmod(timer, 8.0f) < 4.0f;
}

bool MirrorCombatDirector::_build_reaction_active() const {
    return build_window_active(_build_react.reacted, _build_window_timer);
}

// ── M4.1: 画像 + 态势 → 战术状态 (带切换冷却防抖动) ──
void MirrorCombatDirector::_update_tactic(const PlayerHabitProfile& profile,
                                          float dist, float player_hp_pct) {
    if (_tactic_timer > 0) return;
    MirrorTactic next = decide_tactic(profile, dist, player_hp_pct);
    // B5: 反制窗口内构筑身份优先于基础战术; 窗口外完全回到画像.
    if (_build_reaction_active() && _build_counter.tactic != MirrorTactic::ADAPTIVE)
        next = _build_counter.tactic;
    if (next != _tactic) {
        _tactic = next;
        _tactic_timer = 3.0f;   // 3s 内不再切换
        LOG_INFO("[MIRROR] 战术切换 → %s", tactic_name());
        // M1: 战术适应播报 (每个战术一次, 玩家可读); B5 识别后静默, 只留日志
        if (!_b5_silent) _emit_callout(_tactic_callout(_tactic, profile), 3.5f);
    }
}

// ── M4.1 决策纯函数 (验证: 三场景可复现单测) ──
MirrorTactic MirrorCombatDirector::decide_tactic(
    const PlayerHabitProfile& profile, float dist, float player_hp_pct) {
    if (player_hp_pct < 0.30f) {
        return MirrorTactic::ENGAGE_MELEE;              // 低血终结
    }
    if (profile.fight_back_rate > 0.6f) {
        return MirrorTactic::KITE;                      // 受压反击型
    }
    if (profile.fight_back_rate < 0.3f
        && profile.face_enemy_rate > 0.7f) {
        return MirrorTactic::OPEN_RANGED;               // 怂+单向癖
    }
    if (profile.face_enemy_rate > 0.0f
        && profile.face_enemy_rate < 0.35f) {
        return MirrorTactic::ENGAGE_MELEE;              // 四面转
    }
    if (profile.style == PlayerStyle::SNIPER
        || profile.average_distance > 260.0f) {
        return (dist < 4.0f * 32.0f) ? MirrorTactic::KITE
                                     : MirrorTactic::OPEN_RANGED;
    }
    if (profile.aggression_score > 0.55f
        || profile.predict_low_dodge) {
        return MirrorTactic::ENGAGE_MELEE;
    }
    return MirrorTactic::ADAPTIVE;   // 无匹配 → 平衡 (与原行为一致)
}

// ── B5: 构筑 → 反制配置表 (索引 = BuildType 枚举值, 顺序与 build_score.h 一致) ──
// 只调战术/槽/技能偏好/距离; 不加任何数值。台词克制, 不宣告"你已死"。
static const BuildCounter kBuildCounters[] = {
    /*NONE*/            {MirrorTactic::ADAPTIVE,     false, -1, 1.00f, nullptr},
    /*BERSERKER*/       {MirrorTactic::KITE,         true,  -1, 1.10f, "回响: 「你的连段我见过 — 现在轮到我选距离」"},
    /*FIRE_MAGE*/       {MirrorTactic::ENGAGE_MELEE, false, -1, 0.90f, "回响: 「站在远处烧？我偏要贴近」"},
    /*POISON_MASTER*/   {MirrorTactic::KITE,         true,   2, 1.10f, "回响: 「毒是慢性子，我比你更快」"},
    /*TIME_MASTER*/     {MirrorTactic::ENGAGE_MELEE, false, -1, 0.90f, "回响: 「别指望时停救你第二次」"},
    /*SUPPORT*/         {MirrorTactic::ENGAGE_MELEE, false,  0, 0.90f, "回响: 「你的治疗追不上我」"},
    /*PROJECTILE*/      {MirrorTactic::ENGAGE_MELEE, false, -1, 0.85f, "回响: 「弹幕需要距离，我拿走它」"},
    /*ICE_MAGE*/        {MirrorTactic::ENGAGE_MELEE, false,  0, 0.90f, "回响: 「冻结之前，我先到」"},
    /*LIGHTNING_MAGE*/  {MirrorTactic::OPEN_RANGED,  true,  -1, 1.15f, "回响: 「雷要蓄力，我不给你时间」"},
    /*BLEED_BLADE*/     {MirrorTactic::KITE,         true,  -1, 1.10f, "回响: 「流血要交换，我不换」"},
    /*SHADOW_STRIKER*/  {MirrorTactic::ADAPTIVE,     false, -1, 0.85f, "回响: 「连击的起手，我记住了」"},
    /*JUGGERNAUT*/      {MirrorTactic::OPEN_RANGED,  true,   3, 1.15f, "回响: 「硬壳而已，我绕过去」"},
    /*SUMMON_LORD*/     {MirrorTactic::OPEN_RANGED,  false,  3, 1.15f, "回响: 「你的军团，怕的是范围」"},
};

BuildCounter MirrorCombatDirector::counter_for_build(BuildType bt) {
    const int idx = (int)bt;
    constexpr int n = (int)(sizeof(kBuildCounters) / sizeof(kBuildCounters[0]));
    return (idx > 0 && idx < n) ? kBuildCounters[idx] : BuildCounter{};
}

// B5: 触发判定 (纯函数). progress 仅作"构筑成立"门, 动作计数才是核心循环信号.
bool MirrorCombatDirector::should_trigger_build_reaction(
        const BuildReactionState& st, BuildType bt, float progress) {
    if (bt == BuildType::NONE || st.reacted) return false;
    if (st.observing || st.combat_time < 5.0f) return false;
    if (st.skill_actions < 2 && st.attack_actions < 6) return false;
    return progress >= 0.4f;
}

// ── M4.1: 按战术挑选技能 (替代循环轮转: 远程消耗优先弹幕/AOE, 压进优先近战/时停) ──
int MirrorCombatDirector::_pick_skill_for_tactic() const {
    if (_skills.empty()) return -1;
    // B5: 反制窗口内优先构筑反制对应的技能类型 (不覆盖窗口外逻辑).
    if (_build_reaction_active() && _build_counter.skill_type_bias >= 0) {
        for (size_t i = 0; i < _skills.size(); i++)
            if (_skills[i].skill_type == _build_counter.skill_type_bias)
                return (int)i;
    }
    int best = _skill_idx;
    for (size_t i = 0; i < _skills.size(); i++) {
        const auto& ms = _skills[i];
        bool fits = false;
        switch (_tactic) {
        case MirrorTactic::OPEN_RANGED:
            fits = (ms.skill_type == 1 || ms.skill_type == 3);
            break;
        case MirrorTactic::ENGAGE_MELEE:
            fits = (ms.skill_type == 0 || ms.skill_type == 4);
            break;
        case MirrorTactic::KITE:
            fits = (ms.skill_type == 1 || ms.skill_type == 2);
            break;
        default:
            fits = true;
        }
        if (fits) { best = (int)i; break; }
    }
    return best;
}

void MirrorCombatDirector::_tick_tactic_timer(float dt) {
    if (_tactic_timer > 0) _tactic_timer -= dt;
}

// ── M4.3: 武器槽切换 ──
void MirrorCombatDirector::_switch_to_slot(const MirrorWeaponSlot& slot) {
    _total_stages = slot.total_stages;
    _attack_cd = slot.cd;
    for (int i = 0; i < 3; i++) {
        _stage_mults[i]  = slot.mults[i];
        _stage_ranges[i] = slot.ranges[i];
    }
    _combo_stage = 0;   // 换武器重置连招
    // P1: 武器切换也要让玩家看见 (此前只有 LOG_INFO, 招牌"它在适应我"不可感知).
    char callout[96];
    snprintf(callout, sizeof(callout), "回响: 「换成%s — 让你尝尝被克制的滋味」",
             weapon_type_name((WeaponType)slot.type));
    LOG_INFO("[MIRROR] 武器切换 → %s", weapon_type_name((WeaponType)slot.type));
    if (!_b5_silent) _emit_callout(callout, 2.5f);
}

// 战术 → 期望武器族, 切换冷却 2.5s 防抖 (独立于战术冷却)
void MirrorCombatDirector::_sync_weapon_slot() {
    if (_weapon_switch_timer > 0) return;
    bool want_ranged = (_tactic == MirrorTactic::OPEN_RANGED || _tactic == MirrorTactic::KITE);
    if (want_ranged != _slot_is_ranged) {
        _slot_is_ranged = want_ranged;
        _weapon_switch_timer = 2.5f;
        _switch_to_slot(want_ranged ? _slot_ranged : _slot_melee);
    }
}

const char* MirrorCombatDirector::active_weapon_name() const {
    return weapon_type_name((WeaponType)(_slot_is_ranged ? _slot_ranged.type : _slot_melee.type));
}

// ── G52: init 子步骤 ──

// 技能类型从名字识别 (中文/英文双语关键字)。返回 skill_type,
// 并通过引用回填 range / dmg_mult。
// 顺序即优先级: 自愈 > 时停 > 斩 > 罚 > 冰 > 影 > 血 > 召唤 > 默认
static int mirror_classify_skill(const std::string& name, float& range,
                                 float& dmg_mult) {
    if (name.find("愈") != std::string::npos ||
        name.find("Heal") != std::string::npos ||
        name.find("回") != std::string::npos) {
        range = 0;      dmg_mult = 1.0f;  return 2;   // self_heal
    }
    if (name.find("时停") != std::string::npos ||
        name.find("World") != std::string::npos) {
        range = 999;    dmg_mult = 0;     return 4;   // time_stop
    }
    if (name.find("斩") != std::string::npos ||
        name.find("Slash") != std::string::npos) {
        range = 96;     dmg_mult = 1.5f;  return 0;   // melee
    }
    if (name.find("罚") != std::string::npos ||
        name.find("Wrath") != std::string::npos) {
        range = 140;    dmg_mult = 0.8f;  return 3;   // aoe
    }
    if (name.find("冰") != std::string::npos ||
        name.find("Ice") != std::string::npos) {
        range = 200;    dmg_mult = 1.2f;  return 1;   // projectile
    }
    if (name.find("影") != std::string::npos ||
        name.find("Shadow") != std::string::npos) {
        range = 80;     dmg_mult = 2.0f;  return 0;   // melee burst
    }
    if (name.find("血") != std::string::npos ||
        name.find("Blood") != std::string::npos) {
        range = 0;      dmg_mult = 1.3f;  return 2;   // self_buff+heal
    }
    if (name.find("召唤") != std::string::npos ||
        name.find("Summon") != std::string::npos) {
        range = 160;    dmg_mult = 0.6f;  return 3;   // aoe summon
    }
    range = 120;        dmg_mult = 1.0f;  return 1;   // projectile default
}

// M1 "它真的在学我": 开局本命技 + 节奏模仿
static void mirror_init_learning(std::vector<MirrorSkillDef>& skills,
                                 int& skill_idx, float& skill_cd_timer,
                                 float& slot_melee_cd, MirrorAgent* agent) {
    if (!agent) return;
    const auto& prof = agent->profile();
    // 1) 最爱技能开局: Echo 首技 = 玩家本命技能 (面板承诺真上场)。
    //    skill_preference[0..3] 与玩家 skills 顺序对齐; 找最大偏好对应槽位。
    //    自奶技能 (type 2) 不作开场表演。
    int fav = prof.predicted_fav_skill;
    if (fav >= 0 && fav < (int)skills.size()
        && skills[fav].skill_type != 2) {
        skill_idx = fav;
        skill_cd_timer = 1.5f;   // 开场 1.5s 后甩出本命技
        LOG_INFO("[MIRROR] 开局本命技: %s (偏好%.0f%%)",
                 skills[fav].name.c_str(),
                 prof.skill_preference[fav] * 100.0f);
    }
    // 2) 节奏模仿: 攻击 CD 从玩家 attack_frequency 派生 (乱拳玩家→乱拳镜像)
    if (prof.attack_frequency > 0.1f) {
        float cd = 1.0f / prof.attack_frequency;
        slot_melee_cd = (cd < 0.6f) ? 0.6f : (cd > 1.6f) ? 1.6f : cd;
    }
}

// ── G53: init 拆出的两段 ────────────────────────────────────

// 武器槽装配: 近战=玩家武器 (射程钳 96px), 远程=CROSSBOW (射程钳 220px)
// G53: 近战槽装配 (玩家武器, 拳头兜底)
void MirrorCombatDirector::_init_melee_slot(const WeaponDef* wdef) {
    _slot_melee.type   = (int)(wdef ? wdef->type : WeaponType::FIST);
    _slot_melee.total_stages = _total_stages;
    _slot_melee.cd = 1.2f;
    for (int i = 0; i < 3; i++) {
        _slot_melee.mults[i]  = _stage_mults[i];
        _slot_melee.ranges[i] = _stage_ranges[i];
    }
}

// G53: 远程槽装配 (CROSSBOW)
void MirrorCombatDirector::_init_ranged_slot() {
    const auto crossbows = get_weapon_defs_for_type(WeaponType::CROSSBOW);
    const WeaponDef* bow = crossbows.empty() ? nullptr : crossbows[0];
    _slot_ranged.type = (int)WeaponType::CROSSBOW;
    _slot_ranged.total_stages = bow ? bow->stage_count : 1;
    _slot_ranged.cd = 1.4f;   // 远程射速略慢
    for (int i = 0; i < 3; i++) {
        if (bow && i < bow->stage_count) {
            _slot_ranged.mults[i]  = bow->stages[i].damage_multiplier * 0.8f; // 远程略弱
            // G10.7-fix: 弩射程钳 220px (~7 tile 屏内可辨) — 原值 320-384px
            // 屏幕边缘外/刚入视野即三连发 = "超视距瞬间杀" (满血即杀体感)
            float br = bow->stages[i].range * 32.0f;
            _slot_ranged.ranges[i] = (br > 220.0f) ? 220.0f : br;
        } else {
            _slot_ranged.mults[i]  = 0.8f;
            _slot_ranged.ranges[i] = 220.0f;
        }
    }
}

void MirrorCombatDirector::_init_weapon_slots(const WeaponDef* wdef) {
    _total_stages = wdef ? wdef->stage_count : 1;
    for (int i = 0; i < _total_stages && i < 3; i++) {
        if (wdef) {
            _stage_mults[i]  = wdef->stages[i].damage_multiplier;
            // G10.7-fix: Echo 近战射程钳 96px — 镜像 Boss 不得复制玩家长枪
            // 224px 矩形判定在屏幕上形成"超视距瞬杀"体感 (用户实测反馈)
            float mr = wdef->stages[i].range * 32.0f;
            _stage_ranges[i] = (mr > 96.0f) ? 96.0f : mr;
        } else {
            _stage_mults[i]  = 1.0f;
            _stage_ranges[i] = 48.0f;  // 拳头范围
        }
    }

    // M4.3: 武器槽初始化 — 近战=玩家武器, 远程=CROSSBOW
    _init_melee_slot(wdef);
    _init_ranged_slot();
    _slot_is_ranged = false;
}

// 技能镜像: 复制玩家主动技 (类型由名字识别, range/dmg_mult 由识别器回填)
void MirrorCombatDirector::_init_mirror_skills(const Player* player) {
    _skills.clear();
    for (auto& sk : player->skills.active_skills) {
        MirrorSkillDef ms;
        ms.name = sk->name;
        ms.cooldown = sk->cooldown;
        ms.last_used = -99.0f;
        ms.skill_type = mirror_classify_skill(sk->name, ms.range, ms.dmg_mult);
        _skills.push_back(ms);
    }
    _attack_cd = 1.2f;
}

void MirrorCombatDirector::init(const Player* player, Monster* boss,
                                 BossAI* bai, MirrorAgent* agent) {
    if (!player || !boss || !bai) return;
    _boss = boss; _bai = bai;
    _agent = agent;   // M4e: 在线自适应反馈通道
    _combo_stage = 0; _combo_timer = 0; _last_attack = -99.0f;
    _skill_idx = 0; _skill_cd_timer = 0;
    _behavior_state = 0; _decision_timer = 0;
    _preferred_dist = agent ? agent->recommend_distance() : 200.0f;

    // 复制武器3段数据
    _init_weapon_slots(player->weapon.current_def());

    _init_mirror_skills(player);

    // B5: 记录构筑身份但不暴露 (反应在核心循环启动后才生效).
    _build_identity = calculate_build(player).identify();
    _build_react = BuildReactionState{};
    _build_counter = counter_for_build(_build_identity);
    _build_window_timer = 0.0f;
    _b5_silent = false;

    // ── M1: "它真的在学我" ──
    mirror_init_learning(_skills, _skill_idx, _skill_cd_timer,
                        _slot_melee.cd, agent);

    LOG_INFO("[MIRROR] Combat init: stages=%d skills=%d", _total_stages, (int)_skills.size());
}

// ============================================================
// 主循环 — 每帧由 BossSystemDirector::tick 调用
// ============================================================
// ── G53: tick 拆出的四态行为机 ──────────────────────────────

// state 0: approach — 追击到首选距离, 到位则转 attack
void MirrorCombatDirector::_tick_behavior_approach(
    Monster* boss, Player* player, float dt, float dist) {
    if (dist > _preferred_dist * 1.2f) {
        _chase_player(boss, player, dt);
    } else {
        _behavior_state = 1;  // 进入攻击
    }
}

// state 1: attack — 武器连招; 每2次攻击后按冷却决定转 skill 还是回 approach
void MirrorCombatDirector::_tick_behavior_attack(
    Monster* boss, Player* player, double game_time, std::vector<Effect>* effects) {
    _weapon_attack(boss, player, game_time, effects);
    if (_combo_stage == 0) _behavior_state = (_skill_cd_timer <= 0) ? 2 : 0;
}

// state 2: skill — 冷却到点且技能非空时按战术挑选 (替代循环轮转)
void MirrorCombatDirector::_tick_behavior_skill(
    Monster* boss, Player* player, double game_time, std::vector<Effect>* effects) {
    if (_skill_cd_timer > 0 || _skills.empty()) {
        _behavior_state = 0;
        return;
    }
    int pick = _pick_skill_for_tactic();
    if (pick < 0) pick = (_skill_idx + 1) % (int)_skills.size();
    _skill_idx = pick;
    _mirror_skill(boss, player, game_time, _skill_idx, effects);
    _skill_cd_timer = _skills[_skill_idx].cooldown;
    _behavior_state = 0;
}

// state 3: retreat — 后撤到首选距离的 0.6 倍以下
void MirrorCombatDirector::_tick_behavior_retreat(
    Monster* boss, Player* player, float dt, float dist) {
    if (dist >= _preferred_dist * 0.6f) {
        _behavior_state = 0;
        return;
    }
    float dx = boss->entity.rect.x - player->entity.rect.x;
    float dy = boss->entity.rect.y - player->entity.rect.y;
    float len = hypotf(dx, dy);
    if (len > 1) boss->entity.position.x += dx / len * 100.0f * dt;
    if (len > 1) boss->entity.position.y += dy / len * 100.0f * dt;
    boss->entity.sync_rect();
}

// G53: tick 拆出的 M4.1 战术状态机一段 (画像 + 态势 + 冷却 + 武器槽同步)
void MirrorCombatDirector::_tick_tactical_state(float dt, const Player* player,
                                                float dist) {
    if (!_agent) return;
    float php = player->combat.max_hp > 0
        ? (float)player->combat.current_hp / player->combat.max_hp : 0.0f;
    _update_tactic(_agent->profile(), dist, php);
    _tick_tactic_timer(dt);
    // M4.3: 战术 -> 武器槽同步 (2.5s 防抖)
    _sync_weapon_slot();
}

// G53: tick 拆出的 M4e/M2 玩家反馈一段 (闪避检测 + 动作识别)
void MirrorCombatDirector::_tick_player_feedback(Player* player, double game_time) {
    // M4e: 玩家闪避检测 (单帧位移>200px) -> 最近决策视为落空
    float pdx = player->entity.rect.x - _last_player_x;
    float pdy = player->entity.rect.y - _last_player_y;
    if (_agent && (pdx * pdx + pdy * pdy) > 200.0f * 200.0f)
        _agent->report_outcome(false, 0.0f);   // 已反馈过则内部自动跳过
    _last_player_x = player->entity.rect.x;
    _last_player_y = player->entity.rect.y;
    // M2: 玩家实际动作识别 -> 在线准确率反馈
    if (!_agent) return;
    PlayerActionType actual = _detect_player_action(player, game_time,
                                                    pdx, pdy, &_last_player_hp);
    if (actual != PlayerActionType::NONE) _agent->observe_actual(actual);
    // B5: 累计核心循环动作 (不做二次检测, 复用本帧识别结果)
    if (actual == PlayerActionType::SKILL) _build_react.skill_actions++;
    else if (actual == PlayerActionType::ATTACK) _build_react.attack_actions++;
}

// B5: 每帧累计战斗时间/阶段, 满足条件时只触发一次 (不消耗 RNG).
void MirrorCombatDirector::_tick_build_reaction(float dt, Player* player) {
    _build_window_timer += dt;   // 反应窗口周期 (未触发时无意义)
    const bool window_now = _build_reaction_active();
    if (_build_react.reacted && window_now != _build_window_was_active) {
        _tactic_timer = 0.0f;   // 窗口边界: 立即重算, 保证破绽期真的回 base
        _build_window_was_active = window_now;
    }
    if (_build_identity == BuildType::NONE || _build_react.reacted) return;
    _build_react.combat_time += dt;
    _build_react.observing = !_agent || _agent->current_phase() < 2;
    if (_build_react.observing || _build_react.combat_time < 5.0f) return;
    if (_build_react.skill_actions < 2 && _build_react.attack_actions < 6) return;
    // progress 计算较重, 只在动作信号已达标后才算.
    const float progress = calculate_build(player).progress(_build_identity);
    if (!should_trigger_build_reaction(_build_react, _build_identity, progress)) return;
    _build_react.reacted = true;
    _build_window_timer = 0.0f;   // 立即进入第一个反制窗口
    _b5_silent = true;           // 之后不再反复弹提示
    _emit_callout(_build_counter.line ? _build_counter.line
                                      : "回响: 「你的构筑, 我认得」", 3.5f);
    if (auto* pres = ServiceLocator::get<PresentationSystemDirector>()) {
        pres->trigger_shake(CombatFeelSystem::SHAKE_LIGHT *
                            pres->get_theme().camera.shake_scale);
        pres->trigger_hit_flash(0.12f);
    }
    LOG_INFO("[MIRROR] B5 构筑识别 → %s (tactic=%d)",
             BuildScore{}.build_name_cn(_build_identity), (int)_build_counter.tactic);
}

bool MirrorCombatDirector::tick(float dt, Monster* boss, Player* player,
                                 double game_time, MirrorAgent* agent,
                                 std::vector<Effect>* effects) {
    if (!boss || !player) return false;

    float dist = hypotf(
        player->entity.rect.x - boss->entity.rect.x,
        player->entity.rect.y - boss->entity.rect.y);

    // M4.1: 战术状态机 — 画像 + 态势驱动 (带切换冷却)
    _tick_tactical_state(dt, player, dist);
    // B5: 构筑专属反应检测 (批次 1: 只检测/记录, 不改战术)
    _tick_build_reaction(dt, player);
    // M4e/M2: 闪避检测 + 动作识别反馈
    _tick_player_feedback(player, game_time);

    // 每0.5s做一次AI决策
    _decision_timer += dt;
    if (_decision_timer >= 0.5f && agent) {
        _decision_timer = 0.0f;
        _ai_decide(boss, player, game_time, agent);
    }

    // 技能冷却 / 冻结 / 武器切换 三个独立计时器
    if (_skill_cd_timer > 0) _skill_cd_timer -= dt;
    if (_freeze_timer > 0) _freeze_timer -= dt;
    if (_weapon_switch_timer > 0) _weapon_switch_timer -= dt;

    switch (_behavior_state) {
    case 0: _tick_behavior_approach(boss, player, dt, dist); break;
    case 1: _tick_behavior_attack(boss, player, game_time, effects); break;
    case 2: _tick_behavior_skill(boss, player, game_time, effects); break;
    case 3: _tick_behavior_retreat(boss, player, dt, dist); break;
    }
    return true;
}

// ============================================================
// 武器连招 — 模拟玩家3段攻击
// ============================================================
// G53: _weapon_attack 抽出的命中脉冲 VFX
void MirrorCombatDirector::_spawn_hit_vfx(Player* player, bool combo_end,
                                          std::vector<Effect>* effects) {
    if (!effects) return;
    Effect ef;
    ef.kind = "pulse"; ef.duration = 0.25f; ef.elapsed = 0;
    ef.world_x = player->entity.rect.x + player->entity.rect.width / 2;
    ef.world_y = player->entity.rect.y + player->entity.rect.height / 2;
    ef.radius = combo_end ? 40.0f : 24.0f;
    ef.color = combo_end ? Color{200, 50, 40, 180} : Color{160, 80, 60, 140};
    effects->push_back(ef);
}

void MirrorCombatDirector::_weapon_attack(Monster* boss, Player* player,
                                           double gt, std::vector<Effect>* effects) {
    if (gt - _last_attack < _attack_cd) return;
    float dist = hypotf(
        player->entity.rect.x - boss->entity.rect.x,
        player->entity.rect.y - boss->entity.rect.y);
    int stage = _combo_stage;
    float range_px = _stage_ranges[stage];

    if (dist > range_px) { _behavior_state = 0; return; }

    float mult = _stage_mults[stage];
    int raw = (int)(boss->combat.attack * mult * _aggression_bonus);
    // G10.7-fix: Echo 时停期间伤害减半 — 原设计冻结玩家1.5s且自身可输出,
    // 弩三连+技能连发在同一冻结窗口叠加 = "满血瞬间杀"体感 (Q3.12 平衡红线)
    if (_freeze_timer > 0.0f) raw /= 2;
    int dmg = calculate_damage(raw,
        player->combat.get_effective_defense(AttackType::PHYSICAL));
    player->combat.take_damage(dmg);
    if (dmg > 0) {
        player->combat.mark_damage_logged();
        LOG_INFO("[DMG] Echo镜像[%d段] atk=%d mult=%.2f raw=%d → %d 伤害",
            stage + 1, boss->combat.attack, mult * _aggression_bonus, raw, dmg);
    }
    // M4e: 决策结果反馈 (命中/被防)
    if (_agent) _agent->report_outcome(dmg > 0, (float)dmg);
    _last_attack = (float)gt;
    _combo_stage++;
    bool combo_end = (_combo_stage >= _total_stages);
    if (combo_end) {
        _combo_stage = 0;
        _last_attack += 0.4f;  // 收招硬直
    }
    _spawn_hit_vfx(player, combo_end, effects);
}

// ============================================================
// 镜像技能 — 实际效果的Boss版本
// ── G52: _mirror_skill 按技能类型拆为 5 个助手 (原 105 行) ──
// 每个助手负责: 射程判定 → 伤害计算 (时停窗口减半) → 应用 → 日志 → agent
// 反馈。agent 的成败/数值语义必须与原逐 case 完全一致 — 它是在线自适应
// 强化的判断依据, 改错会让 Echo 学错方向且不报错。

// 近战 (type 0): 单体 + 物理防御
void MirrorCombatDirector::mirror_skill_melee( Player* player,
                               const MirrorSkillDef& ms, float dist, int atk) {
    if (dist > ms.range) { _agent->report_outcome(false, 0.0f); return; }
    int raw = (int)(atk * ms.dmg_mult * _aggression_bonus);
    if (_freeze_timer > 0.0f) raw /= 2;   // G10.7-fix: 时停窗口伤害减半
    int dmg = calculate_damage(raw,
        player->combat.get_effective_defense(AttackType::PHYSICAL));
    player->combat.take_damage(dmg);
    LOG_INFO("[MIRROR] 镜像近战 [%s]: raw=%d → %d dmg", ms.name.c_str(), raw, dmg);
    if (dmg > 0) player->combat.mark_damage_logged();
    _agent->report_outcome(dmg > 0, (float)dmg);
}

// 弹幕 (type 1): 三连发, 每发独立过魔防
void MirrorCombatDirector::mirror_skill_projectile( Player* player,
                                    const MirrorSkillDef& ms, float dist,
                                    int atk) {
    if (dist > ms.range) { _agent->report_outcome(false, 0.0f); return; }
    int total_dmg = 0;
    for (int i = 0; i < 3; i++) {
        int raw = (int)(atk * ms.dmg_mult * 0.6f);
        if (_freeze_timer > 0.0f) raw /= 2;
        int dmg = calculate_damage(raw,
            player->combat.get_effective_defense(AttackType::MAGICAL),
            AttackType::MAGICAL);
        player->combat.take_damage(dmg);
        total_dmg += dmg;
        if (dmg > 0) player->combat.mark_damage_logged();
    }
    LOG_INFO("[MIRROR] 镜像弹幕 [%s]: 3发", ms.name.c_str());
    _agent->report_outcome(total_dmg > 0, (float)total_dmg);
}

// 自愈 (type 2): 真回血 (Q3.10: max_hp/15 ≈ 6.7%)
void MirrorCombatDirector::mirror_skill_heal( Monster* boss,
                              const MirrorSkillDef& ms) {
    int heal_amt = boss->combat.max_hp / 15;
    boss->combat.heal(heal_amt);
    LOG_INFO("[MIRROR] 镜像自愈 [%s]: +%d HP", ms.name.c_str(), heal_amt);
    _agent->report_outcome(true, 0.0f);   // 验收: 执行成功正反馈
}

// AOE (type 3): 范围魔伤
void MirrorCombatDirector::mirror_skill_aoe( Player* player,
                             const MirrorSkillDef& ms, float dist, int atk) {
    if (dist > ms.range) { _agent->report_outcome(false, 0.0f); return; }
    int raw = (int)(atk * ms.dmg_mult * _aggression_bonus);
    if (_freeze_timer > 0.0f) raw /= 2;   // G10.7-fix: 时停窗口伤害减半
    int dmg = calculate_damage(raw,
        player->combat.get_effective_defense(AttackType::MAGICAL),
        AttackType::MAGICAL);
    player->combat.take_damage(dmg);
    LOG_INFO("[MIRROR] 镜像AOE [%s]: raw=%d → %d dmg", ms.name.c_str(), raw, dmg);
    if (dmg > 0) player->combat.mark_damage_logged();
    _agent->report_outcome(dmg > 0, (float)dmg);
}

// 时停 (type 4): Phase<2 仅减速, Phase≥2 真冻结 + 三重环演出
void MirrorCombatDirector::mirror_skill_time_stop( Monster* boss,
                                   Player* player, const MirrorSkillDef& ms,
                                   std::vector<Effect>* effects) {
    if (!_agent || _agent->current_phase() < 2) {
        apply_buff(player, "slow", 4);
        LOG_INFO("[MIRROR] 镜像时停 [%s]: 观察期仅减速", ms.name.c_str());
        return;
    }
    _freeze_timer = 1.5f;   // Q3.10: 冻结 3s→1.5s (原 3s 占战斗一半时长,
                                  // 免费输出窗口过大)
    LOG_INFO("[MIRROR] 镜像时停 [%s]: 玩家冻结", ms.name.c_str());
    // G10.7-fix: 发动演出 — 玩家必须"看到时停全过程"而非只承受结果
    if (effects) {
        float bx = boss->entity.rect.x + boss->entity.rect.width / 2;
        float by = boss->entity.rect.y + boss->entity.rect.height / 2;
        for (int ring_i = 0; ring_i < 3; ring_i++) {
            Effect ef;
            ef.kind = "ring";
            ef.world_x = bx; ef.world_y = by;
            ef.radius = 60.0f + ring_i * 50.0f;
            ef.duration = 0.5f; ef.start_delay = ring_i * 0.12f;
            ef.color = Color{130, 80, 220, 200};
            effects->push_back(ef);
        }
    }
    if (auto* audio = ServiceLocator::get<AudioServer>())
        audio->play_sfx("timestop", 0.9f);   // 玩家自己的时停音效 — 听感同源
}

void MirrorCombatDirector::_mirror_skill(Monster* boss, Player* player,
                                          double gt, int idx,
                                          std::vector<Effect>* effects) {
    if (idx < 0 || idx >= (int)_skills.size()) return;
    auto& ms = _skills[idx];
    ms.last_used = (float)gt;
    const float dist = hypotf(
        player->entity.rect.x - boss->entity.rect.x,
        player->entity.rect.y - boss->entity.rect.y);
    const int atk = boss->combat.attack;

    switch (ms.skill_type) {
    case 0: mirror_skill_melee(player, ms, dist, atk); break;
    case 1: mirror_skill_projectile(player, ms, dist, atk); break;
    case 2: mirror_skill_heal(boss, ms); break;
    case 3: mirror_skill_aoe(player, ms, dist, atk); break;
    case 4: mirror_skill_time_stop(boss, player, ms, effects); break;
    default: break;
    }
}

// ============================================================
// AI决策 — MirrorAgent驱动
// ============================================================
void MirrorCombatDirector::_ai_decide(Monster* boss, Player* player,
                                       double gt, MirrorAgent* agent) {
    if (!agent) return;
    MirrorBattleState st = _build_battle_state(boss, player, gt);

    if (_apply_online_action(agent->recommend_action(st))) return;

    PlayerActionType pred = agent->predict_next_action(st);
    agent->on_prediction(pred, st.dist_tiles, st.player_hp_pct,
                         st.player_skills_ready);   // M2
    agent->cache_pred_time((float)gt);              // v1.6-B1.1

    float tactic_dist = _preferred_dist;
    switch (_tactic) {
    case MirrorTactic::OPEN_RANGED: tactic_dist = 260.0f; break;
    case MirrorTactic::ENGAGE_MELEE: tactic_dist = 96.0f;  break;
    case MirrorTactic::KITE:         tactic_dist = 220.0f; break;
    default:                         tactic_dist = 200.0f; break;
    }

    _apply_pressure_close(agent, st, tactic_dist);

    if (agent->should_interrupt_skill(st)) {
        _skill_cd_timer = 0.0f;
        _behavior_state = 2;
        agent->report_interrupt(false);
    }

    agent->debug_behavior_state(_behavior_state);

    _apply_prediction_adjustment(agent, pred, st);
}
MirrorBattleState MirrorCombatDirector::_build_battle_state(Monster* boss, Player* player, double gt) {
    MirrorBattleState st;
    st.boss_hp_pct = boss->combat.max_hp > 0
? (float)boss->combat.current_hp / boss->combat.max_hp : 1.0f;
    st.player_hp_pct = player->combat.max_hp > 0
? (float)player->combat.current_hp / player->combat.max_hp : 1.0f;
    float dx = player->entity.rect.x - boss->entity.rect.x;
    float dy = player->entity.rect.y - boss->entity.rect.y;
    st.dist_tiles = hypotf(dx, dy) / 32.0f;
    st.player_attacking = (gt - player->_last_attack_time < 1.0);
    st.player_using_skill = (gt - player->_last_skill_time < 1.0);
    return st;
}

void MirrorCombatDirector::_apply_pressure_close(MirrorAgent* agent, const MirrorBattleState& st, float tactic_dist) {
    // 压力追击 (M4.1: 压进战术时探测到压力同样贴近)
    if (agent->should_pressure_close(st)) {
_preferred_dist = 80.0f;
_aggression_bonus = 1.3f;
    } else {
_preferred_dist = tactic_dist;
_aggression_bonus = 1.0f;
    }
}

void MirrorCombatDirector::_apply_prediction_adjustment(MirrorAgent* agent, PlayerActionType pred, const MirrorBattleState& st) {
    // 根据预测调整
    if (pred == PlayerActionType::HEAL) {
_skill_cd_timer *= 0.6f;  // 预测喝药→技能加速
    } else if (pred == PlayerActionType::ATTACK && agent->should_pressure_close(st)) {
_behavior_state = 3;  // 预测攻击+可压制→战略后撤
    }
}


// M2: 识别玩家本帧实际动作 — 优先级: 攻击/技能(0.5s内) > 闪避(位移>200px) > 喝药(HP上升)
PlayerActionType MirrorCombatDirector::_detect_player_action(Player* player,
                                                             double gt,
                                                             float dx, float dy,
                                                             float* last_hp) {
    if (gt - player->_last_attack_time < 0.5f) return PlayerActionType::ATTACK;
    if (gt - player->_last_skill_time  < 0.5f) return PlayerActionType::SKILL;
    if (dx * dx + dy * dy > 200.0f * 200.0f)   return PlayerActionType::DODGE;
    float hp = player->combat.current_hp;
    bool healed = (*last_hp > 0.0f) && (hp > *last_hp + 1.0f);
    *last_hp = hp;
    return healed ? PlayerActionType::HEAL : PlayerActionType::NONE;
}

// M4e: 在线决策动作映射 — Thompson 采样臂 → 行为状态
bool MirrorCombatDirector::_apply_online_action(int act) {
    if (act < 0) return false;   // 观察期: 走规则
    switch ((MirrorAction)act) {
    case MirrorAction::APPROACH: _behavior_state = 0; break;
    case MirrorAction::RETREAT:  _behavior_state = 3; break;
    case MirrorAction::SKILL:    _behavior_state = 2; _skill_cd_timer = 0.0f; break;
    case MirrorAction::COMBO:    _behavior_state = 1; break;
    }
    return true;
}

// ============================================================
// 追击移动
// ============================================================
void MirrorCombatDirector::_chase_player(Monster* boss, Player* player, float dt) {
    float dx = player->entity.rect.x - boss->entity.rect.x;
    float dy = player->entity.rect.y - boss->entity.rect.y;
    float len = hypotf(dx, dy);
    if (len < 1) return;
    float speed = boss->ai ? 120.0f : 90.0f;
    boss->entity.position.x += dx / len * speed * dt;
    boss->entity.position.y += dy / len * speed * dt;
    boss->entity.sync_rect();
}
