// M6-HD2D: 场景构建器实现 — GameScene 只读状态 → HD2DDrawItem 列表
// 切片范围: 地板/墙 tile (纯色起步) + 玩家/怪 billboard (贴图) + 特效
// 红线: 只读 gs; 无 gameplay 副作用; 视觉随机只吃 visual_rng (本文件未用随机)
#include "hd2d_scene_builder.h"
#include "hd2d_renderer.h"        // G43: anim_time() 统一动画时间源
#include "combo_vfx_palette.h"    // P3-combo: 三段连击配色/段位 (纯函数)
#include "game/animation/player_avatar.h"
#include "hd2d_scene_view.h"   // G12-4: 只读场景视图
#include "world/game_map.h"
#include "world/challenge_room.h"              // M6-v2a: ChallengePhase
#include "director/boss_system_director.h"     // G12-4: BossSystemDirector::arena
#include "world/ambient_layer.h"               // G12-4: AmbientCfg / 氛围粒子
#include "world/special_room.h"                // M6-v2h: SpecialRoom 图标 key
#include "world/special_room_palette.h"        // P5: 单一色表真相
#include "entities/player.h"
#include "components/element_component.h"       // G12-5: ElementType → 骨骼染色/精灵 key
#include "entities/monster.h"
#include "entities/item.h"                    // M6-v2a: item_icon_key
#include "systems/weapon_component.h"         // M6-v2b: WeaponType/range_indicator
#include "world/npc_system.h"                 // M6-v2a: npc_sprite_key
#include "game/rendering3d/model_cache.h"     // A14: 真 3D 模型缓存 (NPC/道具)
#include "world/biome.h"                      // A2.1: get_biome_for_floor (mote 风格)
#include "entities/boss.h"                    // M6-v2b: BossAI 技能预警只读
#include "systems/weather_system.h"           // 天气系统
#include "resources/resource_manager.h"
#include "rendering/sprite_renderer.h"
#include "config.h"                 // TILE_SIZE
#include "core/logger.h"            // M6-i.1 DEBUG
#include <algorithm>
#include <cstring>
#include <cmath>

namespace hd2d {

// A14: 真 3D 模型共享缓存 (进程内单例 — 同一模型只加载/上传一次)
static ModelCache& _model_cache() {
    static ModelCache cache;
    return cache;
}

// A14: 摆一个真 3D 模型 (脚底贴地; 相机在 +Z 侧 → 模型正面朝 +Z, yaw=0 即面向镜头)
static void _append_model(std::shared_ptr<ModelAsset> model, Vector3 world_pos, float sort_y,
                          float yaw_deg, float blob_width,
                          std::vector<HD2DDrawItem>& out) {
    HD2DDrawItem item;
    item.kind = HD2DDrawItem::Kind::MODEL3D;
    item.world_pos = world_pos;
    item.sort_y = sort_y;
    item.model = model;
    item.model_yaw = yaw_deg;
    item.blob_width = blob_width;
    item.tint = WHITE;
    out.push_back(item);
}

// ── tile 颜色回退: 贴图缺席时的纯色地形 ──
static Color _tile_color(TileType t, bool visible_now) {
    Color base;
    switch (t) {
    case TileType::WALL:      base = {74, 78, 96, 255};  break;
    case TileType::FLOOR:     base = {40, 42, 58, 255};  break;
    case TileType::LAVA:      base = {200, 90, 30, 255}; break;
    case TileType::STAIRS_DOWN: base = {180, 160, 60, 255}; break;
    case TileType::DOOR:      base = {130, 90, 50, 255}; break;
    default:                  base = {46, 48, 64, 255};  break;
    }
    // fog: 已探索不可见 = 压暗 40%
    if (!visible_now) {
        base.r = base.r * 6 / 10; base.g = base.g * 6 / 10; base.b = base.b * 6 / 10;
    }
    return base;
}

// ── M6-i: biome_id → 材质风格映射 (biomes.json 三群系; 未知=通用) ──
static int _biome_material_style(const GameMap& map) {
    const char* id = map.biome_id();
    if (strcmp(id, "forgotten_prison") == 0) return (int)SpriteRenderer::BiomeStyle::PRISON;
    if (strcmp(id, "ash_volcano") == 0)      return (int)SpriteRenderer::BiomeStyle::VOLCANO;
    if (strcmp(id, "void_abyss") == 0)       return (int)SpriteRenderer::BiomeStyle::ABYSS;
    return (int)SpriteRenderer::BiomeStyle::GENERIC;
}

// ── M6-i.1: 群系贴图 key — 全 id → sprites.json 短名 (与 game_map 同修) ──
static const char* _biome_tile_key(const char* biome_id, const char* kind) {
    static char key[48];
    const char* short_id = "";
    if (biome_id && biome_id[0]) {
        if (strcmp(biome_id, "forgotten_prison") == 0) short_id = "prison";
        else if (strcmp(biome_id, "ash_volcano") == 0) short_id = "volcano";
        else if (strcmp(biome_id, "void_abyss") == 0) short_id = "abyss";
    }
    if (short_id[0]) {
        snprintf(key, sizeof(key), "%s_%s", kind, short_id);
        return key;
    }
    return kind;
}

// ── M6-v2a: 群系 tile 贴图解析 — 复用 2D 同源回退链 ──
// (群系 wall_<biome> → 通用 wall → 程序化 procedural_tile, 与 GameMap::draw 一致)
// M6-i: 程序化末端升级为群系风格化材质 (监狱/火山/深渊 各自画法)
struct TileTexPair {
    Texture2D tex = {};
    SpriteDef def;
};

static TileTexPair _resolve_tile_tex(const GameMap& map, const char* kind,
                                      const Color& fallback_color, bool wall) {
    TileTexPair out;
    auto& res = ResourceManager::inst();
    const char* biome_key = _biome_tile_key(map.biome_id(), kind);
    Texture2D biome_tex = res.sprite_by_key(biome_key, out.def);
    if (biome_tex.id > 0) { out.tex = biome_tex; return out; }
    out.def = SpriteDef{};
    Texture2D generic = res.sprite_by_key(kind, out.def);
    if (generic.id > 0) { out.tex = generic; return out; }
    // M6-i: 群系风格化程序材质 (accent = palette 苔藓/特征色; 未配置回退通用)
    char proc_key[56];
    int style = _biome_material_style(map);
    const auto& pal = map.palette();
    bool has_pal = map.has_palette();
    Color accent = has_pal ? pal.wall_moss : fallback_color;
    if (style != (int)SpriteRenderer::BiomeStyle::GENERIC) {
        snprintf(proc_key, sizeof(proc_key), "bio%d_%s_%02x%02x%02x",
                 style, kind, fallback_color.r, fallback_color.g,
                 fallback_color.b);
        out.tex = res.procedural_biome_tile(proc_key, fallback_color, accent,
                                            style, wall);
    } else {
        snprintf(proc_key, sizeof(proc_key), "%s_%02x%02x%02x",
                 kind, fallback_color.r, fallback_color.g, fallback_color.b);
        out.tex = res.procedural_tile(proc_key, fallback_color, wall);
    }
    out.def = SpriteDef{};  // procedural = 整图单帧
    return out;
}

// ── M6-v2h: 特殊房间地板 tint (2D game_map.draw 九色同源) ──
// 已探索但当前不可见的统一压暗 (60% 灰) — 墙/地板/特殊房间共用同一语义
static Color _unexplored_dim(Color c) {
    return Color{(unsigned char)(c.r * 6 / 10), (unsigned char)(c.g * 6 / 10),
                 (unsigned char)(c.b * 6 / 10), c.a};
}

static Color _special_room_tint(const SpecialRoom* sr) {
    Color base = special_room_base_color(sr->type);
    if (sr->triggered) {
        base.r = (unsigned char)(base.r * 0.55f);
        base.g = (unsigned char)(base.g * 0.55f);
        base.b = (unsigned char)(base.b * 0.55f);
    }
    return base;
}

// P5: 只有 FLOOR 在特殊房里转 3D 地形模型; 墙/门保留 quad (保阴影/轮廓)。
bool special_room_floor_uses_3d(bool is_floor, bool in_special_room) {
    return is_floor;  // 特殊房与否不影响 FLOOR 走 3D
}

// P5: rubble 装饰密度 —— 坐标哈希确定性 ≈20%, 不碰 gameplay RNG。
bool rubble_placed(int tx, int ty) {
    const unsigned h = (unsigned)(tx * 73856093) ^ (unsigned)(ty * 19349663);
    return (h % 100u) < 20u;
}

// P5: 特殊房类型色烘进 MODEL3D.tint。tint 与顶点色相乘, 故基色重标定 ×2.4,
// 再乘 triggered(0.55) 与 visible(0.6)。各通道 clamp 到 [1,255] (避免全黑)。
Color special_room_tint_for_model(const SpecialRoom* sr, bool visible_now) {
    if (!sr) return WHITE;
    Color base = special_room_base_color(sr->type);
    int mx = base.r > base.g ? base.r : base.g;
    if (base.b > mx) mx = base.b;
    if (mx <= 0) mx = 1;
    const float dim = (sr->triggered ? 0.55f : 1.0f)
                      * (visible_now ? 1.0f : 0.6f);
    auto ch = [mx, dim](unsigned char v) -> unsigned char {
        int norm = (int)v * 255 / mx;   // 色相拉满
        int out = (int)(norm * dim);
        if (out < 1) out = 1;
        if (out > 255) out = 255;
        return (unsigned char)out;
    };
    return Color{ch(base.r), ch(base.g), ch(base.b), 255};
}

// P5 fix: 只有 FLOOR 真走 3D 才跳过 2D 类型色 decal; STAIRS_DOWN/缺资产回退保留。
bool special_room_tile_decal_needed(bool is_floor_tile, bool use_3d) {
    return !(is_floor_tile && use_3d);
}

// ── M6-v2h: 特殊房间中心图标 key (2D room_* 素材同源) ──
static const char* _special_room_icon_key(SpecialRoomType type) {
    switch (type) {
        case SpecialRoomType::ALTAR:      return "room_altar";
        case SpecialRoomType::TREASURE:   return "room_chest";
        case SpecialRoomType::FOUNTAIN:   return "room_spring";
        case SpecialRoomType::SHOP:       return "room_shop";
        case SpecialRoomType::BLACKSMITH: return "room_blacksmith";
        case SpecialRoomType::LIBRARY:    return "room_library";
        case SpecialRoomType::GAMBLER:    return "room_gambler";
        case SpecialRoomType::SHRINE:     return "room_shrine";
        case SpecialRoomType::SECRET:     return "room_secret";
        default:                          return nullptr;
    }
}

// ── M6-j: 地板装饰 — 坐标确定性哈希 (2D game_map.draw 同款, 零 RNG) ──
// tint 变体 (污渍 6% / 石块 4%) + decal 贴片 (10%: 裂缝 4% / 苔藓 3% / 符文 3%)
static void _apply_floor_decoration(const GameMap& map, int tx, int ty,
                                    bool has_pal, const TilePalette& pal,
                                    Texture2D floor_tex, HD2DDrawItem& item,
                                    std::vector<HD2DDrawItem>& out) {
    if (!has_pal || floor_tex.id <= 0) return;      // 程序化地板自带风格化
    unsigned int h = (unsigned int)tx * 73856093u
                   ^ (unsigned int)ty * 19349663u;
    unsigned int variant = (h ^ (h >> 13)) % 100u;
    if (variant < 6u)        item.tint = pal.floor_dirt;   // 污渍
    else if (variant < 10u)  item.tint = pal.floor_b;      // 石块变体
    unsigned int decal_roll = (h ^ (h >> 7)) % 100u;
    if (decal_roll >= 10u) return;                          // 90% 无装饰
    // decal 类型 + 群系配色 (2D dh 段同源: 裂缝 4% / 苔藓 3% / 符文 3%)
    int kind = (decal_roll < 4u) ? 0 : (decal_roll < 7u) ? 1 : 2;
    Color primary = pal.floor_joint, secondary = pal.wall_highlight;
    const char* biome = map.biome_id();
    if (strcmp(biome, "ash_volcano") == 0)       primary = pal.wall_highlight;
    else if (strcmp(biome, "void_abyss") == 0)    primary = pal.floor_b;
    char dkey[56];
    snprintf(dkey, sizeof(dkey), "decal%d_%02x%02x%02x", kind,
             primary.r, primary.g, primary.b);
    HD2DDrawItem decal;
    decal.kind = HD2DDrawItem::Kind::FLOOR_DECAL;
    decal.world_pos = {(float)tx * TILE_SIZE + TILE_SIZE * 0.5f, 0,
                       (float)ty * TILE_SIZE + TILE_SIZE * 0.5f};
    decal.size = (float)TILE_SIZE;
    decal.texture = ResourceManager::inst().procedural_floor_decal(
        dkey, kind, primary, secondary);
    if (decal.texture.id <= 0) return;
    out.push_back(decal);
}

// ── 地形: 玩家周围可见 tile → 地板/墙 item (M6-v2a: 群系贴图接线) ──
// v1.6 实机反馈: 未探索区画成"暗色岩石块"会从俯视泄露走廊/房间轮廓
// (玩家可提前读出地图布局) → 回归战争迷雾语义: 未探索 = 不绘制 (虚空),
// 已探索不可见 = 压暗 40% 记忆显示。副作用: 未探索岩浆不再入点光表,
// 光不会从黑幕外漏出 (正确性提升)。

// ── A3.2-fix2: 顶面色调映射 — 2D 同源 wall_top/wall_face 通道比 ──
// 3D 顶面复用墙面贴图 (按 wall_face 生成), 乘通道比即得 2D wall_top 色调;
// 实机反馈: 深渊顶面暗同虚空 → 读作"镂空"。无 palette 回退固定提亮。
static Color _wall_top_tint(const GameMap& map, const Color& tint) {
    if (!map.has_palette()) {
        return Color{(unsigned char)std::min(tint.r * 1.4f, 255.0f),
                     (unsigned char)std::min(tint.g * 1.4f, 255.0f),
                     (unsigned char)std::min(tint.b * 1.4f, 255.0f), 255};
    }
    const auto& pal = map.palette();
    auto ch = [](unsigned char top, unsigned char face) {
        float ratio = face > 0 ? (float)top / (float)face : 1.0f;
        return (unsigned char)std::min(ratio * 255.0f, 255.0f);
    };
    return Color{ch(pal.wall_top.r, pal.wall_face.r),
                 ch(pal.wall_top.g, pal.wall_face.g),
                 ch(pal.wall_top.b, pal.wall_face.b), 255};
}

// ── M6-v2a 地形构建子步骤 (G42: 从 166 行的 _build_terrain 拆出, 纯结构搬运) ──

// 视野范围: 以玩家 tile 为中心的安全交集。
// 范围比旧 ±16/±12 大: 相机 440 拉近后视野投影超出旧值 (实测 52% 屏幕是
// ClearBackground), 故取 ±40/±30 并与地图边界求交
static void _terrain_bounds(const GameMap* map, int cx, int cy,
                            int& x0, int& y0, int& x1, int& y1) {
    x0 = std::max(0, cx - 40);
    x1 = std::min(map->width - 1, cx + 40);
    y0 = std::max(0, cy - 30);
    y1 = std::min(map->height - 1, cy + 30);
}

// 贴图回退链 (群系 → 通用 → 程序化), 与 2D 同源; 缺调色板时用兜底纯色
static void _resolve_terrain_textures(const GameMap* map,
                                      TileTexPair& wall_tex, TileTexPair& floor_tex) {
    const auto& pal = map->palette();
    bool has_pal = map->has_palette();
    Color wall_c  = has_pal ? pal.wall_face : Color{60, 60, 80, 255};
    Color floor_c = has_pal ? pal.floor_base : Color{25, 25, 35, 255};
    wall_tex  = _resolve_tile_tex(*map, "wall", wall_c, true);
    floor_tex = _resolve_tile_tex(*map, "floor", floor_c, false);
}

// WALL: 贴图墙 + 顶面色 (A3.2-fix2); 贴图存在时不再叠回退色
static void _emit_wall_item(HD2DDrawItem& item, const GameMap* map,
                            int tx, int ty, const TileTexPair& wall_tex) {
    item.kind = HD2DDrawItem::Kind::WALL_BLOCK;
    item.height = TILE_SIZE * 1.25f;
    item.texture = wall_tex.tex;
    item.tex_src = wall_tex.def.frame_w > 0
        ? SpriteRenderer::frame_rect(wall_tex.def, 0) : Rectangle{};
    // i.1-fix2: 贴图墙不再叠蓝灰回退色 (地板同规则; 压暗由探索态编码)
    if (item.texture.id > 0)
        item.tint = map->isVisible(tx, ty) ? WHITE : Color{153, 153, 153, 255};
    item.top_tint = _wall_top_tint(*map, item.tint);  // A3.2-fix2
}

// DOOR: 竖立贴图面板 (四态纹理走 door.* manifest) + 两侧墙走向探测
static void _emit_door_item(HD2DDrawItem& item, const GameMap* map, int tx, int ty) {
    // M6-v2h: 门 → 竖立贴图面板
    item.kind = HD2DDrawItem::Kind::DOOR_PANEL;
    item.height = TILE_SIZE * 1.05f;
    item.door_state = (int)map->door_state_at(tx, ty);
    // P0: 未触发的挑战房入口门显示紫封印 — 仅 DrawItem 视觉覆盖;
    // GameMap tile 状态与可通行性完全不变 (E 交互仍按 CLOSED 处理).
    const SpecialRoom* sr = map->get_special_room_at(tx, ty);
    if (sr && sr->type == SpecialRoomType::CHALLENGE && !sr->triggered &&
        item.door_state == (int)DoorState::CLOSED) {
        item.door_state = (int)DoorState::SEALED;
    }
    const char* door_id = "door.closed";
    switch ((DoorState)item.door_state) {
        case DoorState::OPEN:   door_id = "door.open";   break;
        case DoorState::LOCKED: door_id = "door.locked"; break;
        case DoorState::SEALED: door_id = "door.sealed"; break;
        default: break;
    }
    item.texture = ResourceManager::inst().tex_by_id(door_id);
    item.tint = map->isVisible(tx, ty) ? WHITE : Color{153, 153, 153, 255};
    // M6-n: 探测门两侧墙走向 → 面板贴墙 (billboard 改 wall-aligned)
    // 左右是墙 = 门嵌在东西走向墙里 → 面板法线沿 Z (axis 0)
    bool wall_lr = map->tile_at(tx - 1, ty) == TileType::WALL ||
                   map->tile_at(tx + 1, ty) == TileType::WALL;
    item.door_axis = wall_lr ? 0 : 1;
}

// N2: 特殊房间纯色 FLOOR_DECAL — 盖住底层贴图 (2D DrawRectangle 同效果)
static void _emit_special_room_floor(const GameMap* map, int tx, int ty,
                                     const HD2DDrawItem& item,
                                     std::vector<HD2DDrawItem>& out) {
    const SpecialRoom* sr = map->get_special_room_at(tx, ty);
    if (!sr) return;
    Color tint = _special_room_tint(sr);
    if (!map->isVisible(tx, ty))
        tint = Color{(unsigned char)(tint.r * 6 / 10),
                     (unsigned char)(tint.g * 6 / 10),
                     (unsigned char)(tint.b * 6 / 10), 255};
    HD2DDrawItem room_floor;
    room_floor.kind = HD2DDrawItem::Kind::FLOOR_DECAL;
    room_floor.world_pos = {(float)tx * TILE_SIZE + TILE_SIZE * 0.5f,
                            0.02f,               // 略高于 base floor (0.01f)
                            (float)ty * TILE_SIZE + TILE_SIZE * 0.5f};
    room_floor.size = (float)TILE_SIZE;
    room_floor.tint = tint;
    room_floor.texture = {};
    room_floor.tex_src = {};
    out.push_back(room_floor);
}

// N5: 楼梯 4 级 3D 立方 (视觉 descending 沿 +Z) + 3 个金色下行箭头
static void _emit_stairs_3d(const GameMap* map, int tx, int ty,
                            std::vector<HD2DDrawItem>& out) {
    float cx = (float)tx * TILE_SIZE + TILE_SIZE * 0.5f;
    float cz = (float)ty * TILE_SIZE + TILE_SIZE * 0.5f;
    for (int s = 0; s < 4; s++) {
        HD2DDrawItem step;
        step.kind = HD2DDrawItem::Kind::STAIR_STEP;
        step.world_pos = {cx, 4.5f - (float)s * 1.8f, cz - 12.0f + (float)s * 8.0f};
        step.size = TILE_SIZE - 4.0f - (float)s * 4.0f;
        step.height = 8.0f;                        // Z 深度
        step.tint = {(unsigned char)(60 + s * 14), (unsigned char)(48 + s * 12),
                     (unsigned char)(26 + s * 8), 255};
        out.push_back(step);
    }
    // 金色箭头 — 3 个大号 FLOOR_DECAL (2D 570-575 chevron 语义)
    for (int c = 0; c < 3; c++) {
        HD2DDrawItem arrow;
        arrow.kind = HD2DDrawItem::Kind::FLOOR_DECAL;
        arrow.world_pos = {cx, 0.20f + (float)c * 0.02f, cz - 8.0f + (float)c * 8.0f};
        arrow.size = 14.0f;
        arrow.tint = {255, 200, 50, 240};
        arrow.texture = {};
        arrow.tex_src = {};
        out.push_back(arrow);
    }
}

// M6-l: Boss FOV 红雾 — Boss 可见但玩家不可见的区域贴红色半透明 quad
// 2D 同款: DrawRectangle({180,40,40,50})
static void _emit_boss_fov_fog(const GameMap* map, int tx, int ty,
                               const HD2DDrawItem& item,
                               std::vector<HD2DDrawItem>& out) {
    if (!map->isBossVisible(tx, ty) || !map->isExplored(tx, ty)
        || map->isVisible(tx, ty))
        return;
    HD2DDrawItem fog;
    fog.kind = HD2DDrawItem::Kind::FLOOR_DECAL;
    fog.world_pos = item.world_pos;
    fog.world_pos.y = 0.06f;
    fog.size = TILE_SIZE;
    fog.tile_x = tx;
    fog.tile_y = ty;
    fog.tint = {180, 40, 40, 50};
    fog.texture = {};
    out.push_back(fog);
}

// FLOOR / STAIRS_DOWN / LAVA: 贴图 + tint + 特殊房间 + 楼梯 3D 化 + 装饰
// P5: 特殊房地板 tint/decal (已从 _emit_floor_item 提取, 控制函数长度)。
// FLOOR 转 3D 后不再画纯色 decal(type tint 已烘进 MODEL3D.tint); 仅非 3D 路径保留。
static void _emit_special_floor_tint(const GameMap* map, int tx, int ty, TileType t,
                                     HD2DDrawItem& item, std::vector<HD2DDrawItem>& out,
                                     bool use_3d) {
    if (t != TileType::FLOOR && t != TileType::STAIRS_DOWN) return;
    const SpecialRoom* sr = map->get_special_room_at(tx, ty);
    if (!sr) return;
    if (!special_room_tile_decal_needed(t == TileType::FLOOR, use_3d)) return;
    item.tint = _special_room_tint(sr);
    if (!map->isVisible(tx, ty)) item.tint = _unexplored_dim(item.tint);
    _emit_special_room_floor(map, tx, ty, item, out);
}

static void _emit_floor_item(HD2DDrawItem& item, const GameMap* map, int tx, int ty,
                             const TileTexPair& floor_tex, bool has_pal,
                             const TilePalette& pal, std::vector<HD2DDrawItem>& out,
                             bool terrain_replaced = false) {
    TileType t = map->tile_at(tx, ty);
    item.kind = HD2DDrawItem::Kind::FLOOR_TILE;
    item.texture = floor_tex.tex;
    item.tex_src = floor_tex.def.frame_w > 0
        ? SpriteRenderer::frame_rect(floor_tex.def, 0) : Rectangle{};
    // 贴图地板不再叠 tint (贴图自带配色; fog 由 renderer 压暗)
    if (item.texture.id > 0) item.tint = WHITE;
    // M6-v2c: LAVA tile 标记 → renderer 岩浆动画 shader 分流
    // (tint 编码探索压暗: 可见=白 / 已探索不可见=60%灰)
    if (t == TileType::LAVA) {
        item.is_lava = true;
        item.texture = {};          // 岩浆走程序化噪声, 弃贴图
        item.tint = map->isVisible(tx, ty) ? WHITE : Color{153, 153, 153, 255};
    }
    // M6-v2h: 特殊房间地板 tint (2D 九色同源; triggered 压暗 55%)
    // N2: 特殊房间另叠 FLOOR_DECAL 盖住底层贴图
    _emit_special_floor_tint(map, tx, ty, t, item, out, terrain_replaced);
    // M6-v2h: 楼梯 tint 换棕金阶调 (2D 60/48/26 系)
    if (t == TileType::STAIRS_DOWN && item.texture.id > 0
        && !map->get_special_room_at(tx, ty))
        item.tint = map->isVisible(tx, ty) ? Color{150, 120, 70, 255}
                                           : Color{90, 72, 42, 255};
    // A20: 雕饰 3D 已自带台阶/地板细节 → 跳过旧几何与贴花
    // N5: 楼梯 4 级 3D 立方 (视觉 descending 沿 +Z 方向)
    if (!terrain_replaced && t == TileType::STAIRS_DOWN && map->isVisible(tx, ty))
        _emit_stairs_3d(map, tx, ty, out);
    // M6-j: 地板装饰 (2D 同款坐标哈希; 只在普通可见地板)
    if (!terrain_replaced && t == TileType::FLOOR && map->isVisible(tx, ty)
        && !map->get_special_room_at(tx, ty))
        _apply_floor_decoration(*map, tx, ty, has_pal, pal,
                                floor_tex.tex, item, out);
}


// ── A20-Terrain: 雕饰地形 3D 替代 ──
// 三群系 × 四类 tile; LAVA 不替代 (保留岩浆 shader);
// 门替换门板为 3D 门框, 但四态叠加装饰 (门楣/锁/封印) 由渲染器保留。缺资产 → 回退原 quad。
static const char* _terrain_biome_short(const char* biome_id) {
    if (!biome_id) return "prison";
    if (strcmp(biome_id, "ash_volcano") == 0) return "volcano";
    if (strcmp(biome_id, "void_abyss") == 0) return "void";
    return "prison";
}

// A20 二次精修: 墙按 tile 坐标确定性选 3 种结构变体 (不吃游戏 RNG)。
static int _wall_variant(int tx, int ty) {
    unsigned h = (unsigned)tx * 73856093u ^ (unsigned)ty * 19349663u;
    return (int)(h % 3u);
}

// 返回模型名 (写入 buf); 返回 false = 该 tile 不用 3D 雕饰
static bool _terrain_model_name(TileType t, const char* biome_short,
                                int tx, int ty, char* buf, size_t buf_size) {
    const char* kind = nullptr;
    switch (t) {
        case TileType::WALL:         kind = "wall";   break;
        case TileType::FLOOR:        kind = "floor";  break;
        case TileType::STAIRS_DOWN:  kind = "stairs"; break;
        case TileType::DOOR:         kind = "door";   break;
        default: return false;   // LAVA 保留原渲染 (岩浆 shader)
    }
    if (t == TileType::WALL)
        snprintf(buf, buf_size, "terrain_wall_%s_v%d", biome_short,
                 _wall_variant(tx, ty));
    else
        snprintf(buf, buf_size, "terrain_%s_%s", kind, biome_short);
    return true;
}

// 若命中雕饰资产: 给主 tile 打 terrain_replaced 标记, 并推一个同位置 MODEL3D 件。
// 主 tile 的全部副作用 (LAVA/特殊房间/门态/fog) 由调用方后续照常处理。
static void _try_terrain_3d(HD2DDrawItem& item, std::vector<HD2DDrawItem>& out,
                            const char* model_name, bool visible_now,
                            float model_yaw = 0.0f, const Color* tint_override = nullptr) {
    auto model = _model_cache().get(model_name);
    if (!model) {
        // 墙变体缺资产 → 回退无后缀名 (= v0); 再缺则彻底回退原 quad
        std::string base(model_name);
        const size_t vpos = base.rfind("_v");
        if (vpos != std::string::npos && vpos + 3 == base.size()
            && (base[vpos + 2] == '0' || base[vpos + 2] == '1'
                || base[vpos + 2] == '2'))
            model = _model_cache().get(base.substr(0, vpos));
    }
    if (!model) return;   // 缺资产 → 原 quad
    item.terrain_replaced = true;
    item.terrain_model = model;
    HD2DDrawItem m;
    m.kind = HD2DDrawItem::Kind::MODEL3D;
    m.world_pos = item.world_pos;
    m.sort_y = (float)item.tile_y * TILE_SIZE;
    m.model = model;
    // P5: 特殊房类型色烘进 tint (与顶点色相乘); 否则 tint 只承载 fog。
    m.tint = tint_override ? *tint_override
                           : (visible_now ? WHITE : Color{153, 153, 153, 255});
    m.model_yaw = model_yaw;   // 门按 door_axis 转 90°, 墙/地板 0
    out.push_back(m);
}

// P5: 按坐标哈希在 FLOOR tile 上追加破碎碎石模型(≈20% 密度)。
// 坐在石板顶(y≈5 > 4.48), 特殊房与普通房都挂; tint 用雾色, yaw 确定性变化。
static void _emit_rubble_if_any(const GameMap* map, int tx, int ty, TileType t,
                                std::vector<HD2DDrawItem>& out) {
    if (t != TileType::FLOOR || !map->isVisible(tx, ty) || !rubble_placed(tx, ty)) return;
    char name[64] = {0};
    snprintf(name, sizeof(name), "terrain_rubble_%s",
             _terrain_biome_short(map->biome_id()));
    auto rubble = _model_cache().get(name);
    if (!rubble) return;
    HD2DDrawItem r;
    r.kind = HD2DDrawItem::Kind::MODEL3D;
    r.world_pos = {(float)tx * TILE_SIZE + TILE_SIZE * 0.5f, 5.0f,
                   (float)ty * TILE_SIZE + TILE_SIZE * 0.5f};
    r.sort_y = (float)ty * TILE_SIZE;
    r.model = rubble;
    r.tint = WHITE;
    r.model_yaw = (float)((tx * 7 + ty * 13) % 4) * 90.0f;
    out.push_back(r);
}

// 单格地形: 主 tile (含全部既有副作用) + 可选 A20 雕饰 3D 替代件
static void _emit_terrain_tile(const GameMap* map, int tx, int ty,
                               const TileTexPair& wall_tex, const TileTexPair& floor_tex,
                               bool has_pal, const TilePalette& pal,
                               std::vector<HD2DDrawItem>& out) {
    TileType t = map->tile_at(tx, ty);
    HD2DDrawItem item;
    item.tile_x = tx; item.tile_y = ty;
    item.world_pos = {(float)tx * TILE_SIZE + TILE_SIZE * 0.5f, 0,
                      (float)ty * TILE_SIZE + TILE_SIZE * 0.5f};
    item.size = (float)TILE_SIZE;
    if (!map->isExplored(tx, ty)) return;   // v1.6: 未探索 → 虚空
    item.tint = _tile_color(t, map->isVisible(tx, ty));
    // P5: 特殊房间仅 FLOOR 转 3D (墙/门仍 quad), LAVA 不替代。
    char model_name[64] = {0};
    const SpecialRoom* sr_here = map->get_special_room_at(tx, ty);
    const bool special_floor_3d = (t == TileType::FLOOR) && (sr_here != nullptr);
    const bool use_3d = (special_floor_3d || !sr_here)
        && _terrain_model_name(t, _terrain_biome_short(map->biome_id()),
                               tx, ty, model_name, sizeof(model_name));
    if (t == TileType::WALL)
        _emit_wall_item(item, map, tx, ty, wall_tex);
    else if (t == TileType::DOOR)
        _emit_door_item(item, map, tx, ty);
    else
        _emit_floor_item(item, map, tx, ty, floor_tex, has_pal, pal, out, use_3d);
    // 门框: door_axis=1 (贴南北墙) 时转 90° 让正面朝走廊
    const float door_yaw = (t == TileType::DOOR && item.door_axis == 1) ? 90.0f : 0.0f;
    if (use_3d) {
        Color model_tint = WHITE;
        if (special_floor_3d)
            model_tint = special_room_tint_for_model(sr_here, map->isVisible(tx, ty));
        _try_terrain_3d(item, out, model_name, map->isVisible(tx, ty), door_yaw, &model_tint);
    }
    _emit_rubble_if_any(map, tx, ty, t, out);
    out.push_back(item);
    _emit_boss_fov_fog(map, tx, ty, item, out);
}

static void _build_terrain(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    const GameMap* map = view.game_map;
    if (!map) return;

    int cx = 0, cy = 0;
    if (view.player) {
        cx = (int)(view.player->entity.rect.x / TILE_SIZE);
        cy = (int)(view.player->entity.rect.y / TILE_SIZE);
    }
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    _terrain_bounds(map, cx, cy, x0, y0, x1, y1);

    // v2a: 与 2D 同源的贴图回退链 (群系 → 通用 → 程序化)
    TileTexPair wall_tex, floor_tex;
    _resolve_terrain_textures(map, wall_tex, floor_tex);
    const auto& pal = map->palette();
    bool has_pal = map->has_palette();

    for (int ty = y0; ty <= y1; ty++)
        for (int tx = x0; tx <= x1; tx++)
            _emit_terrain_tile(map, tx, ty, wall_tex, floor_tex, has_pal, pal, out);
}

// ── M6-m: 怪物 sprite key 映射 (与 monster.cpp _monster_sprite_key 同源) ──
static const char* _monster_sprite_key_for_3d(const Monster& m) {
    if (m.is_boss) return nullptr;
    switch (m.monster_type) {
        case MonsterType::BOMBER:    return "mon_bomber";
        case MonsterType::TANK:      return "mon_tank";
        case MonsterType::CHARGER:   return "mon_charger";
        case MonsterType::SUMMONER:  return "mon_summoner";
        case MonsterType::SHAMAN:    return "mon_shaman";
        default: break;
    }
    const auto& name = m.name;
    if (name.find("史莱姆") != std::string::npos) return "mon_slime";
    if (name.find("骨") != std::string::npos || name.find("骷髅") != std::string::npos)
        return "mon_skeleton";
    if (name.find("萨满") != std::string::npos || name.find("法师") != std::string::npos)
        return "mon_shaman";
    if (name.find("潜伏") != std::string::npos || name.find("潜行者") != std::string::npos)
        return "mon_shadow_stalker";
    if (name.find("刺客") != std::string::npos) return "mon_shadow_assassin";
    if (name.find("火魔") != std::string::npos) return "mon_fire_imp";
    if (name.find("守卫") != std::string::npos) return "mon_tank";
    if (name.find("兽人") != std::string::npos)
        return (name.find("精英") != std::string::npos) ? "mon_elite_orc" : "mon_orc";
    return "mon_orc";
}

// G12-5: 元素核心 → 披风染色。披风贴图是浅灰 (226,228,234), tint 走乘法,
// 所以这里取饱和色才能出正的 红/蓝/绿; 未选元素 = 白 (浅灰原样, 中性)
static Color elementCapeTint(ElementType e) {
    switch (e) {
        case ElementType::FIRE:   return {245, 95, 80, 255};
        case ElementType::ICE:    return {95, 165, 255, 255};
        case ElementType::POISON: return {75, 225, 90, 255};
        default:                  return {255, 255, 255, 255};
    }
}

// G12-5: 元素核心 → billboard 回退精灵 key (镜像 player.cpp::_player_sprite_key)
static const char* elementPlayerSpriteKey(ElementType e) {
    switch (e) {
        case ElementType::FIRE:   return "player_fire";
        case ElementType::ICE:    return "player_ice";
        case ElementType::POISON: return "player_poison";
        default:                  return "player_default";
    }
}

static bool buildPlayerAvatar(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    if (!view.player_avatar_fn || !view.player) return false;   // G12-4: 无骨骼形象则走 billboard
    const auto* avatar = view.player_avatar_fn();
    if (!avatar || !avatar->active()) return false;
    const auto& player = *view.player;
    const Color e_tint = elementCapeTint(player.element.type);    // G12-5: 披风染色
    const auto parts = avatar->worldParts(player);
    const auto& rect = player.entity.rect;
    const Vector3 feet = {rect.x + rect.width * 0.5f, 0, rect.y + rect.height * 0.5f};
    for (const auto& ghost : player.dodge.ghosts()) {
        const float alpha = 120.f * (1.f - ghost.age / DodgeComponent::kGhostLife);
        if (alpha <= 0) continue;
        const Vector3 ghost_feet = {feet.x + ghost.pos.x - player.entity.position.x,
                                   feet.y, feet.z + ghost.pos.y - player.entity.position.y};
        appendAvatarParts(parts, ghost_feet, ghost.pos.y,
                          static_cast<unsigned char>(alpha), 0, out, e_tint);
    }
    // A5-T5-fix: avatar parts 不用 blob shadow (矩形 quad 可见), 完全依赖 depth shadow
    appendAvatarParts(parts, feet, rect.y, 255, 0.f, out, e_tint);
    return true;
}

static void buildStaticPlayer(const hd2d::SceneView& view, int anim_frame, std::vector<HD2DDrawItem>& out) {
    auto& res = ResourceManager::inst();
    HD2DDrawItem item;
    item.kind = HD2DDrawItem::Kind::ENTITY_BILLBOARD;
    const auto& r = view.player->entity.rect;
    item.world_pos = {r.x + r.width * 0.5f, 0, r.y + r.height * 0.5f};
    item.size = 36.0f;
    item.sort_y = r.y;
    item.outline = true;
    SpriteDef def;
    item.texture = res.sprite_by_key(elementPlayerSpriteKey(view.player->element.type), def);
    if (item.texture.id > 0)
        item.tex_src = SpriteRenderer::frame_rect(def, anim_frame);
    else item.tint = {90, 160, 255, 255};
    item.flip_x = (view.player->direction == Direction::LEFT);
    Vector2 sq = view.player->dodge.squash_scale();
    item.scale_w = sq.x; item.scale_h = sq.y;
    for (const auto& g : view.player->dodge.ghosts()) {
        float ga = 120.0f * (1.0f - g.age / DodgeComponent::kGhostLife);
        if (ga <= 0.0f) continue;
        HD2DDrawItem gh = item;
        gh.world_pos = {g.pos.x + r.width * 0.5f, 0, g.pos.y + r.height * 0.5f};
        gh.sort_y = g.pos.y;
        gh.tint = {255, 255, 255, (unsigned char)ga};
        gh.outline = false;
        out.push_back(gh);
    }
    out.push_back(item);
}

static void _build_entities(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out,
                            bool part_color_ready) {
    auto& res = ResourceManager::inst();
    int anim_frame = ((int)(HD2DRenderer::inst().anim_time() * 4)) & 1;
    if (view.player && view.player->combat.is_alive
        && (!part_color_ready || !buildPlayerAvatar(view, out)))
        buildStaticPlayer(view, anim_frame, out);
    if (!view.monsters) return;   // G12-4: 无怪物集合的场景跳过 (约定: nullptr = 子系统缺失)
    for (auto& m : *view.monsters) {
        if (!m || !m->combat.is_alive) continue;
        // A6-S1: 骨骼皮肤命中 → 逐件 pro 片 (无 blob shadow, 依赖 depth shadow), 否则旧 billboard 原样
        if (auto* skav = m->skeleton_avatar(); skav && skav->active()) {
            const auto& mr = m->entity.rect;
            // A17-Monster: 与玩家一致用 flip_x=false — 朝向统一由 facing_yaw 表达,
            // 避免左右镜像与 yaw 转身叠加导致朝向错乱 (2D 纸偶路径仍用 facing() 镜像)
            const auto parts = skav->part_draws({}, false);
            if (!parts.empty()) {
                appendAvatarParts(parts, {mr.x + mr.width * 0.5f, 0, mr.y + mr.height * 0.5f},
                                  mr.y, 255, 0.f, out);
                continue;
            }
        }
        HD2DDrawItem item;
        item.kind = HD2DDrawItem::Kind::ENTITY_BILLBOARD;
        const auto& r = m->entity.rect;
        item.world_pos = {r.x + r.width * 0.5f, 0, r.y + r.height * 0.5f};
        item.size = 34.0f;
        item.sort_y = r.y;
        item.outline = true;
        SpriteDef def;
        const char* skey = !m->sprite_override.empty() ? m->sprite_override.c_str()
                                                       : _monster_sprite_key_for_3d(*m);
        if (skey) item.texture = res.sprite_by_key(skey, def);
        if (item.texture.id > 0)
            item.tex_src = SpriteRenderer::frame_rect(def, anim_frame);
        else item.tint = {220, 80, 80, 255};
        out.push_back(item);
    }
}

// ── 特效: active_effects 存活项 → 3D 特效 (A10) ──
static bool fx_slash_arc(const Effect& e, HD2DDrawItem& item, float fx_height) {
    if (e.kind == "slash_arc_1") {
        item.kind = HD2DDrawItem::Kind::FX_RING_3D;
        item.size = e.radius * 1.0f;
        item.height = 4.0f;
        item.tint = Color{255, 240, 200, 255};
        return true;
    }
    if (e.kind == "slash_arc_2") {
        item.kind = HD2DDrawItem::Kind::FX_RING_3D;
        item.size = e.radius * 1.2f;
        item.height = 5.0f;
        item.tint = Color{255, 250, 220, 255};
        return true;
    }
    if (e.kind == "slash_arc_3") {
        item.kind = HD2DDrawItem::Kind::FX_RING_3D;
        item.size = e.radius * 1.5f;
        item.height = 8.0f;
        item.tint = Color{255, 255, 240, 255};
        return true;
    }
    return false;
}

static bool fx_slash_trail(const Effect& e, HD2DDrawItem& item, float fx_height) {
    if (e.kind == "slash_fragment" ||
        (e.kind == "slash_arc_2" && e.elapsed > e.duration * 0.3f) ||
        (e.kind == "slash_arc_3" && e.elapsed > e.duration * 0.2f)) {
        item.kind = HD2DDrawItem::Kind::FX_PARTICLE;
        item.size = e.radius * 0.4f;
        item.tint = Color{255, 255, 220, 255};
        return true;
    }
    if (e.kind == "slash_arc_3_ground" ||
        (e.kind == "slash_arc_3" && e.elapsed > e.duration * 0.5f)) {
        item.kind = HD2DDrawItem::Kind::FX_RING_3D;
        item.world_pos = {e.world_x, 1.0f, e.world_y};
        item.size = e.radius * 0.8f;
        item.height = 2.0f;
        item.tint = Color{255, 220, 100, 200};
        return true;
    }
    return false;
}

static bool fx_slash(const Effect& e, HD2DDrawItem& item, float fx_height) {
    if (fx_slash_arc(e, item, fx_height)) return true;
    if (fx_slash_trail(e, item, fx_height)) return true;
    return false;
}

// G42: 穿透系特效查表 (原 43 行 if 链; 本 fx 系列最后一个)
// end_mode: 0=无目标点 1=落点=target 2=固定 +30 偏移 beam 3=落点爆炸(世界坐标)
struct FxPierceRule {
    const char* kind;
    HD2DDrawItem::Kind draw_kind;
    float size;
    int end_mode;
    Color tint;
};

static const FxPierceRule kFxPierceRules[] = {
    {"pierce_beam_1",       HD2DDrawItem::Kind::FX_BEAM_3D,       3.0f,  1, {100, 180, 255, 255}},
    {"pierce_beam_2",       HD2DDrawItem::Kind::FX_BEAM_3D,       5.0f,  1, {120, 200, 255, 255}},
    {"pierce_beam_3",       HD2DDrawItem::Kind::FX_BEAM_3D,      10.0f,  1, {150, 220, 255, 255}},
    {"pierce_beam_3_split", HD2DDrawItem::Kind::FX_BEAM_3D,       4.0f,  2, {100, 180, 255, 200}},
    {"beam_hit",            HD2DDrawItem::Kind::FX_EXPLOSION_3D, 20.0f, 3, {180, 230, 255, 255}},
};

static bool fx_pierce(const Effect& e, HD2DDrawItem& item, float fx_height) {
    // ★ 语义保全 (同前几个 fx 表): 原链顺序为
    //   pierce_beam_1/2/3 → pierce_beam_3_split → beam_hit
    //   beam_hit 那条例外条件同时含 beam_1/2/3 的 elapsed 判定, 但它排在
    //   三条基础 beam **之后**, 故基础 beam 命中时不会走到 beam_hit;
    //   那些 elapsed 条件实际只对独立的 beam_hit kind 生效 (同前几个表的
    //   "|| 兼容两种 kind" 写法)。表驱动保持该顺序语义即可。
    for (const FxPierceRule& r : kFxPierceRules) {
        if (e.kind != r.kind) continue;
        item.kind = r.draw_kind;
        item.size = r.size;
        item.tint = r.tint;
        if (r.end_mode == 1) {
            item.end_pos = {e.target_x, fx_height, e.target_y};
        } else if (r.end_mode == 2) {
            // 分叉 beam: 固定 +30 偏移 (原分支里的字面量)
            item.end_pos = {e.target_x + 30.0f, fx_height, e.target_y};
        } else if (r.end_mode == 3) {
            item.world_pos = {e.target_x, fx_height, e.target_y};
        }
        return true;
    }
    return false;
}

static bool fx_smash(const Effect& e, HD2DDrawItem& item, float fx_height) {
    if (e.kind == "smash_impact_1") {
        item.kind = HD2DDrawItem::Kind::FX_EXPLOSION_3D;
        item.size = e.radius * 0.9f;
        item.tint = Color{255, 180, 50, 255};
        return true;
    }
    if (e.kind == "smash_impact_2") {
        item.kind = HD2DDrawItem::Kind::FX_EXPLOSION_3D;
        item.size = e.radius * 1.1f;
        item.tint = Color{255, 200, 70, 255};
        return true;
    }
    if (e.kind == "smash_impact_3") {
        item.kind = HD2DDrawItem::Kind::FX_EXPLOSION_3D;
        item.size = e.radius * 1.5f;
        item.tint = Color{255, 220, 100, 255};
        return true;
    }
    if (e.kind == "ground_crack" ||
        (e.kind == "smash_impact_3" && e.elapsed > e.duration * 0.4f)) {
        item.kind = HD2DDrawItem::Kind::FX_RING_3D;
        item.world_pos = {e.world_x, 1.0f, e.world_y};
        item.size = e.radius * 0.8f;
        item.height = 1.5f;
        item.tint = Color{255, 140, 40, 220};
        return true;
    }
    if (e.kind == "smash_impact_3_shockwave" ||
        (e.kind == "smash_impact_3" && e.elapsed > e.duration * 0.6f)) {
        item.kind = HD2DDrawItem::Kind::FX_RING_3D;
        item.size = e.radius * 1.2f;
        item.height = 6.0f;
        item.tint = Color{255, 240, 180, 200};
        return true;
    }
    return false;
}

static bool fx_whip(const Effect& e, HD2DDrawItem& item, float fx_height) {
    if (e.kind == "whip_arc_1") {
        item.kind = HD2DDrawItem::Kind::FX_RING_3D;
        item.size = e.radius * 0.9f;
        item.height = 4.0f;
        item.tint = Color{220, 100, 255, 255};
        return true;
    }
    if (e.kind == "whip_arc_2") {
        item.kind = HD2DDrawItem::Kind::FX_RING_3D;
        item.size = e.radius * 1.1f;
        item.height = 5.0f;
        item.tint = Color{240, 120, 255, 255};
        return true;
    }
    if (e.kind == "whip_arc_3") {
        item.kind = HD2DDrawItem::Kind::FX_RING_3D;
        item.size = e.radius * 1.3f;
        item.height = 8.0f;
        item.tint = Color{255, 150, 255, 255};
        return true;
    }
    if (e.kind == "whip_trail" ||
        (e.kind == "whip_arc_2" && e.elapsed > e.duration * 0.2f) ||
        (e.kind == "whip_arc_3" && e.elapsed > e.duration * 0.15f)) {
        item.kind = HD2DDrawItem::Kind::FX_PARTICLE;
        item.size = e.radius * 0.3f;
        item.tint = Color{220, 100, 255, 220};
        return true;
    }
    if (e.kind == "whip_arc_3_chain" ||
        (e.kind == "whip_arc_3" && e.elapsed > e.duration * 0.5f)) {
        item.kind = HD2DDrawItem::Kind::FX_BEAM_3D;
        item.size = 3.0f;
        item.end_pos = {e.target_x, fx_height, e.target_y};
        item.tint = Color{200, 80, 240, 200};
        return true;
    }
    return false;
}

static constexpr float kFxHeightNone = -1.0f;   // 哨兵: 不赋 height

// G42: bolt 系特效查表 (原 57 行 if 链; 纯数据映射, 无逻辑分叉)
// 一条目 = {kind, DrawItem kind, size, 目标点模式, tint}
//   终点模式: 0=无目标点(爆炸/粒子) 1=用 target 2=spread 偏移 3=落点=target
struct FxBoltRule {
    const char* kind;
    HD2DDrawItem::Kind draw_kind;
    float size;
    int end_mode;
    Color tint;
};

static const FxBoltRule kFxBoltRules[] = {
    {"bolt_spread_1",          HD2DDrawItem::Kind::FX_BEAM_3D,       3.0f,  1, {255, 220, 100, 255}},
    {"bolt_spread_2",          HD2DDrawItem::Kind::FX_BEAM_3D,       5.0f,  1, {255, 235, 130, 255}},
    {"bolt_spread_3",          HD2DDrawItem::Kind::FX_EXPLOSION_3D, 25.0f, 0, {255, 255, 220, 255}},
    {"bolt_spread_3_beam",     HD2DDrawItem::Kind::FX_BEAM_3D,      15.0f, 1, {255, 255, 240, 255}},
    {"bolt_spread_3_spread_1", HD2DDrawItem::Kind::FX_BEAM_3D,       6.0f,  2, {255, 240, 150, 220}},
    {"bolt_spread_3_spread_2", HD2DDrawItem::Kind::FX_BEAM_3D,       6.0f,  2, {255, 240, 150, 220}},
    {"bolt_spread_3_spread_3", HD2DDrawItem::Kind::FX_BEAM_3D,       6.0f,  2, {255, 240, 150, 220}},
    {"bolt_spread_3_trail",    HD2DDrawItem::Kind::FX_PARTICLE,     15.0f, 0, {255, 250, 200, 240}},
    {"bolt_spread_3_hit",      HD2DDrawItem::Kind::FX_EXPLOSION_3D, 20.0f, 3, {255, 255, 255, 255}},
};

static bool fx_bolt(const Effect& e, HD2DDrawItem& item, float fx_height) {
    // ★ 语义保全说明: 原 if 链中 "bolt_spread_3" 排在其 trail/hit 时序项
    //   **之前**, 所以 bolt_spread_3 永远只产基础爆炸; 那两个
    //   `elapsed > duration*k` 条件只对独立的 _trail/_hit kind 生效
    //   (写成 || 是为兼容两种 kind 走同一映射)。
    //   改为表驱动后必须保持该顺序语义 — 故不预置 bolt_spread_3 的时序分支,
    //   否则会改变它的产出。
    for (const FxBoltRule& r : kFxBoltRules) {
        if (e.kind != r.kind) continue;
        item.kind = r.draw_kind;
        item.size = r.size;
        item.tint = r.tint;
        if (r.end_mode == 1) {
            item.end_pos = {e.target_x, fx_height, e.target_y};
        } else if (r.end_mode == 2) {
            // spread 三连: 1 左偏 / 2 右偏 / 3 下偏
            float tx = e.target_x + (e.kind == "bolt_spread_3_spread_1" ? -40.0f
                                   : e.kind == "bolt_spread_3_spread_2" ?  40.0f : 0.0f);
            float ty = e.target_y + (e.kind == "bolt_spread_3_spread_3" ? 40.0f : 0.0f);
            item.end_pos = {tx, fx_height, ty};
        } else if (r.end_mode == 3) {
            item.world_pos = {e.target_x, fx_height, e.target_y};
        }
        return true;
    }
    return false;
}

// G42: 火/冰系特效查表 (原 49 行 if 链)
// end_mode: 0=无目标点 1=落点=target 2=贴地 world_pos 3=冰刺固定偏移 end_pos
struct FxFireIceRule {
    const char* kind;
    HD2DDrawItem::Kind draw_kind;
    float size_scale;   // 乘 e.radius; <0 表示改用 abs_size 绝对尺寸
    float abs_size;
    float height;
    int end_mode;
    Color tint;
};

static const FxFireIceRule kFxFireIceRules[] = {
    {"fireball",       HD2DDrawItem::Kind::FX_EXPLOSION_3D, 1.3f, 0.0f,  kFxHeightNone, 0, {255, 120, 30, 255}},
    {"fireball_trail", HD2DDrawItem::Kind::FX_PARTICLE,     0.6f, 0.0f,  kFxHeightNone, 0, {255, 80, 20, 200}},
    {"fireball_hit",   HD2DDrawItem::Kind::FX_EXPLOSION_3D, -1.0f, 30.0f, kFxHeightNone, 1, {255, 200, 50, 255}},
    {"ice_nova",       HD2DDrawItem::Kind::FX_RING_3D,      1.2f, 0.0f,  8.0f,          0, {120, 220, 255, 255}},
    {"frostbite",      HD2DDrawItem::Kind::FX_RING_3D,      1.2f, 0.0f,  8.0f,          0, {120, 220, 255, 255}},
    {"ice_spike",      HD2DDrawItem::Kind::FX_BEAM_3D,     -1.0f, 2.0f,  kFxHeightNone, 3, {180, 240, 255, 220}},
    {"ice_ground",     HD2DDrawItem::Kind::FX_RING_3D,      0.9f, 0.0f,  1.5f,          2, {150, 230, 255, 180}},
};

static bool fx_fire_ice(const Effect& e, HD2DDrawItem& item, float fx_height) {
    // 语义保全 (同前三个表): fireball / ice_nova 排在各自"按时序追加"项
    // 之前, 永远只产基础形态; elapsed>duration*k 只对独立 kind 生效。
    for (const FxFireIceRule& r : kFxFireIceRules) {
        if (e.kind != r.kind) continue;
        item.kind = r.draw_kind;
        item.size = r.size_scale < 0.0f ? r.abs_size : e.radius * r.size_scale;
        if (r.height != kFxHeightNone) item.height = r.height;
        item.tint = r.tint;
        if (r.end_mode == 1) {
            item.world_pos = {e.target_x, fx_height, e.target_y};
        } else if (r.end_mode == 2) {
            item.world_pos = {e.world_x, 1.0f, e.world_y};
        } else if (r.end_mode == 3) {
            // 冰刺: 固定 +25 偏移的立起 beam (原分支里的字面量)
            item.end_pos = {e.world_x + 25.0f, fx_height + 20.0f, e.world_y};
        }
        return true;
    }
    return false;
}

static bool fx_lightning(const Effect& e, HD2DDrawItem& item, float fx_height) {
    if (e.kind == "lightning" || e.kind == "chain_lightning") {
        item.kind = HD2DDrawItem::Kind::FX_BEAM_3D;
        item.size = 4.0f;
        item.end_pos = {e.target_x, fx_height, e.target_y};
        item.tint = Color{200, 220, 255, 255};
        return true;
    }
    if (e.kind == "lightning_branch" ||
        (e.kind == "lightning" && e.elapsed > e.duration * 0.3f) ||
        (e.kind == "chain_lightning" && e.elapsed > e.duration * 0.2f)) {
        item.kind = HD2DDrawItem::Kind::FX_BEAM_3D;
        item.size = 2.5f;
        float offset = 30.0f;
        item.end_pos = {e.target_x + offset, fx_height, e.target_y};
        item.tint = Color{180, 200, 255, 200};
        return true;
    }
    if (e.kind == "lightning_hit" ||
        (e.kind == "lightning" && e.elapsed > e.duration * 0.6f)) {
        item.kind = HD2DDrawItem::Kind::FX_EXPLOSION_3D;
        item.world_pos = {e.target_x, fx_height, e.target_y};
        item.size = 18.0f;
        item.tint = Color{220, 240, 255, 255};
        return true;
    }
    return false;
}

// G42: 毒/影系特效查表 (原 50 行 if 链)
// 一条目 = {kind, 绘制 kind, size 系数, height, 地面高度(-1=不覆写), tint}
// height/ground_y 用哨兵值表示"保留原分支语义, 不赋值" (见下)

struct FxPoisonShadowRule {
    const char* kind;
    HD2DDrawItem::Kind draw_kind;
    float size_scale;
    float height;
    float ground_y;
    Color tint;
};

static const FxPoisonShadowRule kFxPoisonShadowRules[] = {
    {"poison",          HD2DDrawItem::Kind::FX_PARTICLE, 0.6f,  kFxHeightNone, -1.0f, {120, 220, 60, 220}},
    {"poison_ring",     HD2DDrawItem::Kind::FX_RING_3D,  0.8f,  3.0f, 2.0f,          {100, 180, 40, 180}},
    {"poison_ground",   HD2DDrawItem::Kind::FX_RING_3D,  1.0f,  1.0f, 0.5f,          {80, 160, 30, 150}},
    {"shadow_strike",   HD2DDrawItem::Kind::FX_RING_3D,  1.1f,  6.0f, -1.0f,         {100, 40, 140, 240}},
    {"shadow_fragment", HD2DDrawItem::Kind::FX_PARTICLE, 0.4f,  kFxHeightNone, -1.0f, {80, 20, 120, 200}},
    {"shadow_ground",   HD2DDrawItem::Kind::FX_RING_3D,  0.9f,  1.5f, 0.5f,          {60, 10, 80, 200}},
};

static bool fx_poison_shadow(const Effect& e, HD2DDrawItem& item, float fx_height) {
    // ★ 语义保全 (同 fx_bolt/fx_generic): 原链中 poison 与 shadow_strike
    //   排在其"按时序追加"项之前, 永远只产基础形态; 那些 elapsed>duration*k
    //   条件实际只对独立的 _ring/_ground/_fragment kind 生效。
    for (const FxPoisonShadowRule& r : kFxPoisonShadowRules) {
        if (e.kind != r.kind) continue;
        item.kind = r.draw_kind;
        item.size = e.radius * r.size_scale;
        if (r.height != kFxHeightNone) item.height = r.height;
        if (r.ground_y >= 0.0f) item.world_pos = {e.world_x, r.ground_y, e.world_y};
        item.tint = r.tint;
        return true;
    }
    return false;
}

// G42: 通用特效查表 (原 54 行 if 链)
// 一条目 = {kind, 绘制 kind, size 系数, tint, 是否贴地压到 y=0.5}
// height 用哨兵值 kNan 表示"沿用默认, 不赋值" — 原代码中 ring 类显式设
// height, 而 spark/smoke/frenzy 等粒子分支并不设置 (保持 HD2DDrawItem 默认值)。
// 表驱动时若一律赋 0 会改变那些粒子的渲染高度, 故需保留"不赋值"语义。
struct FxGenericRule {
    const char* kind;
    HD2DDrawItem::Kind draw_kind;
    float size_scale;
    float height;
    Color tint;
    bool ground_at_half;
};


static const FxGenericRule kFxGenericRules[] = {
    {"ring",            HD2DDrawItem::Kind::FX_RING_3D,  0.7f,  3.0f, {255, 255, 200, 220}, false},
    {"pulse",           HD2DDrawItem::Kind::FX_RING_3D,  0.7f,  3.0f, {255, 255, 200, 220}, false},
    {"spark",           HD2DDrawItem::Kind::FX_PARTICLE, 0.35f, kFxHeightNone, {255, 240, 180, 200}, false},
    {"smoke",           HD2DDrawItem::Kind::FX_PARTICLE, 0.35f, kFxHeightNone, {255, 240, 180, 200}, false},
    {"blood_frenzy",    HD2DDrawItem::Kind::FX_PARTICLE, 0.5f,  kFxHeightNone, {200, 40, 50, 220},   false},
    {"blood_pool",      HD2DDrawItem::Kind::FX_RING_3D,  1.0f,  1.0f, {150, 20, 30, 180},   true},
    {"summon_spirit",   HD2DDrawItem::Kind::FX_RING_3D,  0.9f,  5.0f, {220, 220, 255, 220}, false},
    {"summon_particle", HD2DDrawItem::Kind::FX_PARTICLE, 0.4f,  kFxHeightNone, {240, 240, 255, 200}, false},
    {"summon_circle",   HD2DDrawItem::Kind::FX_RING_3D,  1.1f,  1.0f, {200, 200, 255, 180}, true},
};

static bool fx_generic(const Effect& e, HD2DDrawItem& item, float fx_height) {
    // ★ 语义保全 (同 fx_bolt): 原链中 blood_frenzy / summon_spirit 排在它们
    //   的"按时序追加"项之前, 故这两个 kind 永远只产基础形态; 那些
    //   elapsed > duration*k 条件实际只对独立的 _pool/_particle/_circle
    //   kind 生效 (用 || 让两种 kind 走同一映射)。表驱动后不可给它们预置
    //   时序分支, 否则改变产出。
    for (const FxGenericRule& r : kFxGenericRules) {
        if (e.kind != r.kind) continue;
        item.kind = r.draw_kind;
        item.size = e.radius * r.size_scale;
        if (r.height != kFxHeightNone) item.height = r.height;
        item.tint = r.tint;
        if (r.ground_at_half) item.world_pos = {e.world_x, 0.5f, e.world_y};
        return true;
    }
    return false;
}

static bool fx_apply_effect_group(const Effect& e, HD2DDrawItem& item, float fx_height) {
    if (fx_slash(e, item, fx_height)) return true;
    if (fx_pierce(e, item, fx_height)) return true;
    if (fx_smash(e, item, fx_height)) return true;
    if (fx_whip(e, item, fx_height)) return true;
    if (fx_bolt(e, item, fx_height)) return true;
    if (fx_fire_ice(e, item, fx_height)) return true;
    if (fx_lightning(e, item, fx_height)) return true;
    if (fx_poison_shadow(e, item, fx_height)) return true;
    if (fx_generic(e, item, fx_height)) return true;
    return false;
}

// P3-combo: 从 Effect 的真实判定几何构造攻击弧 DrawItem.
static HD2DDrawItem fx_make_arc(const Effect& e, const HD2DDrawItem& base, float fx_height) {
    HD2DDrawItem arc = base;
    arc.kind = HD2DDrawItem::Kind::FX_ARC_3D;
    arc.size = e.range_px;                 // 真实判定 range, 不乘表现系数
    arc.fan_angle = combo_direction_angle((int)e.direction);
    arc.fx_shape = e.hit_shape;
    arc.fx_width = e.width_px;
    // +8 仅抬升渲染高度避免地板遮挡; x/z 判定范围不变
    arc.world_pos = {e.origin.x, fx_height + 8.0f, e.origin.y};
    arc.sort_y = e.world_y;
    return arc;
}

static void fx_append_effect(const Effect& e, std::vector<HD2DDrawItem>& out) {
    HD2DDrawItem item;
    float fx_height = 8.0f;
    item.world_pos = {e.world_x, fx_height, e.world_y};
    Color bright = e.color;
    bright.r = (unsigned char)std::min(255, (int)e.color.r + 40);
    bright.g = (unsigned char)std::min(255, (int)e.color.g + 40);
    bright.b = (unsigned char)std::min(255, (int)e.color.b + 40);
    bright.a = 255;
    item.tint = bright;
    if (!fx_apply_effect_group(e, item, fx_height)) {
        item.kind = HD2DDrawItem::Kind::FX_QUAD;
        item.size = e.radius * 0.6f;
    }
    // P3-combo: 武器连击特效 — tier 色 + 按真实判定几何画形状.
    // 尺寸/位置取 AttackGeometry 原值 (player_controller stamp), 绝不乘系数.
    const int tier = combo_tier(e.kind.c_str());
    if (tier >= 0) {
        item.tint = combo_tint(tier);
        if (e.hit_shape >= 1 && e.hit_shape <= 3) {
            const HD2DDrawItem arc = fx_make_arc(e, item, fx_height);
            if (e.kind.rfind("slash_arc_", 0) == 0) item = arc;  // 圆环→真实形状
            else out.push_back(arc);  // stage2: 保留冲击波 + 叠加胶囊
        }
    }
    item.sort_y = e.world_y;
    out.push_back(item);
}

static void _build_effects(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    for (const auto& e : view.effects) {
        if (e.elapsed >= e.duration) continue;
        fx_append_effect(e, out);
    }
}


// ── A15/A19: icon key → 掉落物 3D 模型名 ──
// A19: 8 种护甲各有专属模型 (原全挤在 item_armor / item_robe 两个); 缺资产 → 回退 billboard
struct GroundItemModelMap { const char* icon_key; const char* model_name; };
static const GroundItemModelMap kGroundItemModels[] = {
    {"weapon_dagger", "item_dagger"},
    {"weapon_sword", "item_sword"},
    {"weapon_spear", "item_spear"},
    {"weapon_nunchaku", "item_nunchaku"},
    {"weapon_crossbow", "item_crossbow"},
    {"item_charm", "item_charm"},
    {"item_armor_leather", "item_armor_leather"},
    {"item_armor_chain", "item_armor_chain"},
    {"item_armor_iron", "item_armor_iron"},
    {"item_armor_scale", "item_armor_scale"},
    {"item_armor_plate", "item_armor_plate"},
    {"item_armor_rune", "item_armor_rune"},
    {"item_armor_ice", "item_armor_ice"},
    {"item_armor_robe", "item_armor_robe"},
    {"item_potion_red", "item_potion_red"},
    {"item_potion_blue", "item_potion_blue"},
};

static const char* _ground_item_model_name(const char* ikey) {
    if (!ikey) return nullptr;
    for (const auto& kv : kGroundItemModels)
        if (strcmp(kv.icon_key, ikey) == 0) return kv.model_name;
    return nullptr;
}

// A15: ArenaObjectType → 模型名 (五型全有资产; 缺失 → nullptr 走 billboard)
static const char* _arena_model_name(ArenaObjectType type) {
    switch (type) {
        case ArenaObjectType::EXPLOSIVE_BARREL: return "arena_barrel";
        case ArenaObjectType::HEALING_TOTEM:     return "arena_totem";
        case ArenaObjectType::POISON_POOL:       return "arena_pool";
        case ArenaObjectType::ROCK:              return "arena_rock";
        case ArenaObjectType::SPIKE:            return "arena_spike";
    }
    return nullptr;
}

// A15: 掉落物确定性散摆 yaw (tile 坐标 hash, 同格恒定, 非视觉随机)
static float _scatter_yaw(int tile_x, int tile_y) {
    unsigned h = (unsigned)tile_x * 73856093u ^ (unsigned)tile_y * 19349663u;
    return (float)(h % 360u);
}

// A15: 桶引信红色脉冲 tint (timer>0); 非桶/未点燃 → 白 (模型与 billboard 共用)
static Color _arena_pulse_tint(const ArenaObject& ao) {
    if (ao.type != ArenaObjectType::EXPLOSIVE_BARREL || ao.timer <= 0.0f) return WHITE;
    float pulse = 0.6f + 0.4f * sinf((float)HD2DRenderer::inst().anim_time() * 14.0f);
    return Color{(unsigned char)255, (unsigned char)(150 * pulse),
                 (unsigned char)(100 * pulse), 255};
}

// A21: 3D 掉落物摆放高度。A20 雕饰地板是 y=0~4.48 的实体石板,
// 掉落物模型平躺(y=0~3); 放 y=0 会被石板埋住(看不见)。2D/无雕饰地板保持 0。
float ground_item_model_y(bool terrain_active) {
    return terrain_active ? 6.0f : 0.0f;
}

// 当前掉落格是否实际绘制 A20 雕饰模型。
// 特殊房间、LAVA、缺资产格会走旧 quad/decal，不能把物品抬高悬空。
static bool _terrain_active_for(const GameMap* map, int tx, int ty) {
    if (!map) return false;
    const bool in_special = map->get_special_room_at(tx, ty) != nullptr;
    if (in_special && !special_room_floor_uses_3d(true, true)) return false;
    if (map->tile_at(tx, ty) != TileType::FLOOR) return false;
    char name[64];
    if (!_terrain_model_name(map->tile_at(tx, ty), _terrain_biome_short(map->biome_id()),
                             tx, ty, name, sizeof(name)))
        return false;
    return _model_cache().get(name) != nullptr;
}

// A15: 掉落物 -> 真 3D 模型; false = 无映射/缺资产, 调用方回退 billboard
static bool _try_ground_item_model(const DroppedItem& d, const char* ikey,
                                   std::vector<HD2DDrawItem>& out, float item_y) {
    const char* mname = _ground_item_model_name(ikey);
    if (!mname) return false;
    auto model = _model_cache().get(mname);
    if (!model) return false;
    const float wx = (float)d.tile_x * TILE_SIZE + TILE_SIZE * 0.5f;
    const float wz = (float)d.tile_y * TILE_SIZE + TILE_SIZE * 0.5f;
    _append_model(model, {wx, item_y, wz}, (float)d.tile_y * TILE_SIZE,
                  _scatter_yaw(d.tile_x, d.tile_y), 9.0f, out);
    return true;
}

// A15-fix: 兜底可见 —— 无 icon key / 缺贴图 / 模型缺失的物品也必须画出来
// (否则会出现「看不见却能按 E 捡走」, 且它更近时还会抢走你看得见那件的拾取)
static void _emit_item_fallback(const DroppedItem& d, std::vector<HD2DDrawItem>& out,
                                float item_y) {
    auto model = _model_cache().get("item_potion_red");
    if (!model) return;
    const float wx = (float)d.tile_x * TILE_SIZE + TILE_SIZE * 0.5f;
    const float wz = (float)d.tile_y * TILE_SIZE + TILE_SIZE * 0.5f;
    _append_model(model, {wx, item_y, wz}, (float)d.tile_y * TILE_SIZE,
                   _scatter_yaw(d.tile_x, d.tile_y), 9.0f, out);
    out.back().tint = d.item ? d.item->color : Color{200, 200, 200, 255};
}

// ── M6-v2a: 地面物品 → 3D 模型优先 / billboard 回退 / 兜底可见 ──
static void _build_ground_items(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    auto& res = ResourceManager::inst();
    for (const auto& d : view.dropped) {
        if (!d.item) continue;
        if (view.game_map && !view.game_map->isVisible(d.tile_x, d.tile_y)) continue;
        // A15-fix3: 墙/关闭门格上的掉落不画 — 模型会被墙体包住, 但 FOV 认为可见 → 会变成「空地上有 E」
        if (view.game_map && !view.game_map->is_walkable(d.tile_x, d.tile_y)) continue;
        const float item_y = ground_item_model_y(
            _terrain_active_for(view.game_map, d.tile_x, d.tile_y));
        const char* ikey = item_icon_key(d.item.get());
        if (ikey && _try_ground_item_model(d, ikey, out, item_y)) continue;
        HD2DDrawItem item;
        item.kind = HD2DDrawItem::Kind::ENTITY_BILLBOARD;
        item.world_pos = {(float)d.tile_x * TILE_SIZE + TILE_SIZE * 0.5f, item_y,
                          (float)d.tile_y * TILE_SIZE + TILE_SIZE * 0.5f};
        item.size = 24.0f;                     // 拾取物小一号
        item.sort_y = (float)d.tile_y * TILE_SIZE;
        SpriteDef def;
        if (ikey) item.texture = res.sprite_by_key(ikey, def);
        if (item.texture.id > 0) {
            item.tex_src = SpriteRenderer::frame_rect(def, 0);
            item.tint = WHITE;
            out.push_back(item);
            continue;
        }
        _emit_item_fallback(d, out, item_y);
    }
}

// P5-fix2: 贴地陷阱高度 —— 与掉落物同理, A20 石板顶 ≈4.48,
// 有 3D 石板时抬到 5.0 (高于石板, 与 rubble 一致), 否则贴地 0.08。
float arena_flat_object_y(bool terrain_active) {
    return terrain_active ? 5.0f : 0.08f;
}

// A15: Arena billboard 回退 (程序化贴图; POOL/SPIKE 贴地 decal)
static void _emit_arena_billboard(const ArenaObject& ao, bool terrain_active,
                                  std::vector<HD2DDrawItem>& out) {
    auto& res = ResourceManager::inst();
    int type_idx = static_cast<int>(ao.type);
    char key[32];
    snprintf(key, sizeof(key), "arena_prop_%d", type_idx);
    Texture2D tex = res.procedural_arena_prop(key, type_idx, Color{100, 100, 100, 255});
    if (tex.id <= 0) return;
    HD2DDrawItem item;
    item.world_pos = {(float)ao.tile_x * TILE_SIZE + TILE_SIZE * 0.5f, 0,
                      (float)ao.tile_y * TILE_SIZE + TILE_SIZE * 0.5f};
    item.tile_x = ao.tile_x;
    item.tile_y = ao.tile_y;
    item.size = 28.0f;
    item.sort_y = (float)ao.tile_y * TILE_SIZE;
    item.texture = tex;
    item.tex_src = {0, 0, 32, 32};
    if (ao.type == ArenaObjectType::POISON_POOL ||
        ao.type == ArenaObjectType::SPIKE) {
        item.kind = HD2DDrawItem::Kind::FLOOR_DECAL;
        item.world_pos.y = arena_flat_object_y(terrain_active);
        item.size = TILE_SIZE;
    } else {
        item.kind = HD2DDrawItem::Kind::ENTITY_BILLBOARD;
    }
    item.tint = _arena_pulse_tint(ao);
    out.push_back(item);
}

// A15: Arena 道具 → 真 3D 模型; false = 缺资产, 回退 billboard (桶脉冲 tint 保留)
static bool _try_arena_model(const ArenaObject& ao, bool terrain_active,
                             std::vector<HD2DDrawItem>& out) {
    const char* mname = _arena_model_name(ao.type);
    if (!mname) return false;
    auto model = _model_cache().get(mname);
    if (!model) return false;
    const float wx = (float)ao.tile_x * TILE_SIZE + TILE_SIZE * 0.5f;
    const float wz = (float)ao.tile_y * TILE_SIZE + TILE_SIZE * 0.5f;
    const bool flat = (ao.type == ArenaObjectType::POISON_POOL ||
                       ao.type == ArenaObjectType::SPIKE);
    _append_model(model, {wx, flat ? arena_flat_object_y(terrain_active) : 0.0f, wz},
                  (float)ao.tile_y * TILE_SIZE, 0.0f, flat ? 0.0f : 16.0f, out);
    out.back().tint = _arena_pulse_tint(ao);
    return true;
}

// ── M6-k: Arena 物件 → 3D 模型优先 / billboard 回退 (桶/图腾/毒池/岩石/尖刺) ──
static void _build_arena_objects(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    const GameMap* map = view.game_map;
    if (!map) return;
    static bool logged = false;
    if (!logged) { logged = true; LOG_INFO("[M6k] arena_objects count=%d", (int)map->arena_objects.size()); }
    for (const auto& ao : map->arena_objects) {
        if (!ao.active) continue;
        if (!map->isVisible(ao.tile_x, ao.tile_y)) continue;
        // P5-fix2: arena 陷阱在 FLOOR 格上, 若该格有 A20 3D 石板则抬到石板顶。
        const bool terrain_active = _terrain_active_for(map, ao.tile_x, ao.tile_y);
        if (_try_arena_model(ao, terrain_active, out)) continue;
        _emit_arena_billboard(ao, terrain_active, out);
    }
}

// ── M6-v2a: 未完成 NPC → billboard (npc_sprite_key 楼层映射) ──
// A15-Guard: 守卫楼层 → 在守卫旁立一面旗帜 (guard_banner); 优先右侧, 不可走则左/下
static void _emit_guard_banner(const hd2d::SceneView& view, const NpcView& npc,
                               std::vector<HD2DDrawItem>& out) {
    if (!is_guard_floor(view.current_floor)) return;
    int fx = npc.tile_x + 2, fy = npc.tile_y;
    if (view.game_map && !view.game_map->is_walkable(fx, fy)) {
        if (view.game_map->is_walkable(npc.tile_x - 2, npc.tile_y)) { fx = npc.tile_x - 2; fy = npc.tile_y; }
        else if (view.game_map->is_walkable(npc.tile_x, npc.tile_y + 2)) { fx = npc.tile_x; fy = npc.tile_y + 2; }
    }
    if (auto banner = _model_cache().get("guard_banner")) {
        _append_model(banner, {(float)fx * TILE_SIZE + TILE_SIZE * 0.5f, 0,
                               (float)fy * TILE_SIZE + TILE_SIZE * 0.5f},
                      (float)fy * TILE_SIZE, 0.0f, 16.0f, out);
    }
}

static void _build_npcs(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    auto& res = ResourceManager::inst();
    for (const auto& npc : view.npc_views) {
        if (view.game_map && !view.game_map->isVisible(npc.tile_x, npc.tile_y)) continue;
        // A15-Guard: 按 NPC 个体选模型 — 守卫楼层按对话状态切 guard_alert/guard_interacted
        const char* skey = npc_model_key(view.current_floor, npc.finished);
        const float wx = (float)npc.tile_x * TILE_SIZE + TILE_SIZE * 0.5f;
        const float wz = (float)npc.tile_y * TILE_SIZE + TILE_SIZE * 0.5f;
        if (auto* skav = view.npc_avatar(npc.npc_id); skav && skav->active()) {
            const auto parts = skav->part_draws({}, false);
            if (!parts.empty()) {
                appendAvatarParts(parts, {wx, 0, wz},
                                  (float)npc.tile_y * TILE_SIZE, 255, 0.f, out);
                continue;
            }
        }
        // A14: 真 3D 低模 (模型名 = 楼层素材名 npc_1/2/3/blacksmith); 缺失 → 纸片回退
        if (auto model = _model_cache().get(skey)) {
            _append_model(model, {wx, 0, wz}, (float)npc.tile_y * TILE_SIZE,
                          0.0f, 18.0f, out);
        } else {
            HD2DDrawItem item;
            item.kind = HD2DDrawItem::Kind::ENTITY_BILLBOARD;
            item.world_pos = {wx, 0, wz};
            item.size = 34.0f;
            item.sort_y = (float)npc.tile_y * TILE_SIZE;
            item.outline = true;
            SpriteDef def;
            item.texture = res.sprite_by_key(skey, def);
            if (item.texture.id > 0) {
                item.tex_src = SpriteRenderer::frame_rect(def, 0);
                item.tint = WHITE;
                out.push_back(item);
            }
        }
        // A15-Guard: 守卫旁立旗
        _emit_guard_banner(view, npc, out);
    }
}

// ── M6-v2h: 特殊房间中心图标 → 贴地小 billboard (2D room_* 素材同源) ──
// triggered 后不画 (2D 同条件); 缺素材跳过
// N2: 菱形嵌纹 — 房间内每个地板 tile 中心添加亮色 diamond decal (2D 同款)
static void _emit_room_inlay_decals(const GameMap& map, const SpecialRoom& sr,
                                    std::vector<HD2DDrawItem>& out) {
    Color base = _special_room_tint(&sr);
    Color inlay = {(unsigned char)(base.r * 2 > 255 ? 255 : base.r * 2),
                   (unsigned char)(base.g * 2 > 255 ? 255 : base.g * 2),
                   (unsigned char)(base.b * 2 > 255 ? 255 : base.b * 2), 150};
    int sx0 = std::max(0, sr.rx), sx1 = std::min(map.width, sr.rx + sr.rw);
    int sy0 = std::max(0, sr.ry), sy1 = std::min(map.height, sr.ry + sr.rh);
    for (int ty = sy0; ty < sy1; ty++) {
        for (int tx = sx0; tx < sx1; tx++) {
            if (map.tile_at(tx, ty) != TileType::FLOOR) continue;
            HD2DDrawItem decal;
            decal.kind = HD2DDrawItem::Kind::FLOOR_DECAL;
            decal.world_pos = {(float)tx * TILE_SIZE + TILE_SIZE * 0.5f,
                               0.12f,               // 高于地板+tint, 避免 z-fight
                               (float)ty * TILE_SIZE + TILE_SIZE * 0.5f};
            decal.size = TILE_SIZE * 0.35f;          // 菱形尺寸 (tile 中心小 diamond)
            decal.tint = inlay;
            decal.texture = {};
            decal.tex_src = {};
            out.push_back(decal);
        }
    }
}

// 房间中心图标 (2D room_* 素材同源); 无素材 key 或加载失败则不产出
static void _emit_room_icon(ResourceManager& res, const SpecialRoom& sr,
                            std::vector<HD2DDrawItem>& out) {
    const char* ikey = _special_room_icon_key(sr.type);
    if (!ikey) return;
    HD2DDrawItem item;
    item.kind = HD2DDrawItem::Kind::ROOM_ICON;
    item.world_pos = {(float)sr.cx * TILE_SIZE + TILE_SIZE * 0.5f, 0,
                      (float)sr.cy * TILE_SIZE + TILE_SIZE * 0.5f};
    item.size = TILE_SIZE * 0.75f;
    item.sort_y = (float)sr.cy * TILE_SIZE;
    SpriteDef def;
    item.texture = res.sprite_by_key(ikey, def);
    if (item.texture.id <= 0) return;
    item.tex_src = SpriteRenderer::frame_rect(def, 0);
    item.tint = WHITE;
    out.push_back(item);
}

// M6-v2h: 特殊房间地板 (嵌纹 + 中心图标) — 未触发才画 (2D 同条件)
// A14: 特殊房间实物低模 (宝箱/祭坛/泉水) — 定义在 _build_special_rooms 之后
static void _emit_room_prop(const SpecialRoom& sr, std::vector<HD2DDrawItem>& out);

// A14: 挑战房装饰 — 四角立柱火盆 + 上墙挂旗 + 传送门石框 (按挑战阶段三态)
// 阶段: INACTIVE/UNLOCKED=沉睡(灰) / ARMED..REWARD=封印(红) / CLEARED/PORTAL_ACTIVE=激活(青)
static const char* _challenge_gate_model(int phase) {
    if (phase >= 7) return "room_challenge_gate_active";
    if (phase >= 2) return "room_challenge_gate_sealed";
    return "room_challenge_gate";
}

static void _emit_challenge_decor(const hd2d::SceneView& view, const SpecialRoom& sr,
                                  std::vector<HD2DDrawItem>& out) {
    const int phase = view.challenge_ctrl ? (int)view.challenge_ctrl->phase() : 0;
    const bool cleared = phase >= 7;
    const int left = sr.rx + 1, right = sr.rx + sr.rw - 2;
    const int top = sr.ry + 1, bottom = sr.ry + sr.rh - 2;
    const int corners[4][2] = {{left, top}, {right, top}, {left, bottom}, {right, bottom}};
    for (const auto& corner : corners) {
        auto model = _model_cache().get(cleared ? "room_challenge_pillar_used"
                                                : "room_challenge_pillar");
        if (!model) continue;
        _append_model(model, {(float)corner[0] * TILE_SIZE + TILE_SIZE * 0.5f, 0,
                              (float)corner[1] * TILE_SIZE + TILE_SIZE * 0.5f},
                      (float)corner[1] * TILE_SIZE, 0.0f, 16.0f, out);
    }
    const int banners[2][2] = {{sr.rx + 2, sr.ry + 1}, {sr.rx + sr.rw - 3, sr.ry + 1}};
    for (const auto& tile : banners) {
        auto model = _model_cache().get(cleared ? "room_challenge_banner_used"
                                                : "room_challenge_banner");
        if (!model) continue;
        _append_model(model, {(float)tile[0] * TILE_SIZE + TILE_SIZE * 0.5f,
                              cleared ? 0.0f : 20.0f,
                              (float)tile[1] * TILE_SIZE + TILE_SIZE * 0.5f - 10.0f},
                      (float)tile[1] * TILE_SIZE, 0.0f, 12.0f, out);
    }
    // 门框朝向房间中心
    const int portal_x = sr.portal_tx > 0 ? sr.portal_tx : sr.cx;
    const int portal_y = sr.portal_ty > 0 ? sr.portal_ty : sr.cy;
    const float dir_x = (float)(sr.cx - portal_x);
    const float dir_z = (float)(sr.cy - portal_y);
    float yaw = 0.0f;
    if (std::fabs(dir_x) > std::fabs(dir_z)) yaw = (dir_x > 0.0f) ? 90.0f : -90.0f;
    else if (dir_z < 0.0f) yaw = 180.0f;
    auto gate = _model_cache().get(_challenge_gate_model(phase));
    if (gate) {
        _append_model(gate, {(float)portal_x * TILE_SIZE + TILE_SIZE * 0.5f, 0,
                             (float)portal_y * TILE_SIZE + TILE_SIZE * 0.5f},
                      (float)portal_y * TILE_SIZE, yaw, 30.0f, out);
    }
}

static void _build_special_rooms(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    const GameMap* map = view.game_map;
    if (!map) return;
    auto& res = ResourceManager::inst();
    for (const auto& sr : map->special_rooms) {
        if (sr.type == SpecialRoomType::CHALLENGE) {
            _emit_challenge_decor(view, sr, out);   // A14: 挑战房装饰 + 三态门框
            continue;
        }
        if (sr.triggered) {
            _emit_room_prop(sr, out);   // A14: 用后保留残迹 (开箱/灰坛/枯泉), 不再整个消失
            continue;
        }
        _emit_room_inlay_decals(*map, sr, out);
        _emit_room_icon(res, sr, out);
        _emit_room_prop(sr, out);   // A14: 宝箱/祭坛/泉水 真 3D 实物
    }
}

// A18-Landmark: 地标房间 → lm_<landmark_id> 模型 (9 件, 三群系各 3)。
// landmark_id 为空或模型缺失 → 返回 false, 调用方回退旧路径 (地板染色 + 2D 图标)。
static bool _emit_landmark_prop(const SpecialRoom& sr, std::vector<HD2DDrawItem>& out) {
    if (sr.landmark_id.empty()) return false;
    const std::string model_name = "lm_" + sr.landmark_id;
    auto model = _model_cache().get(model_name);
    if (!model) return false;
    const float wx = (float)sr.cx * TILE_SIZE + TILE_SIZE * 0.5f;
    const float wz = (float)sr.cy * TILE_SIZE + TILE_SIZE * 0.5f;
    _append_model(model, {wx, 0, wz}, (float)sr.cy * TILE_SIZE, 0.0f, 26.0f, out);
    return true;
}

// A14: 特殊房间实物低模 (宝箱/祭坛/泉水) — 与房间中心图标并存 (图标=贴地提示)
// 已触发 (used) 时改用残迹模型: 开盖空箱 / 灰暗熄灭祭坛 / 干涸开裂泉水
static void _emit_room_prop(const SpecialRoom& sr, std::vector<HD2DDrawItem>& out) {
    // A18: 地标房间用独立模型 (不进 switch 的 used 残迹体系)
    if (sr.type == SpecialRoomType::LANDMARK) {
        _emit_landmark_prop(sr, out);
        return;
    }
    const char* model_name = nullptr;
    const char* used_name = nullptr;
    switch (sr.type) {
        case SpecialRoomType::TREASURE:   model_name = "chest";        used_name = "chest_open";        break;
        case SpecialRoomType::ALTAR:      model_name = "altar";        used_name = "altar_used";        break;
        case SpecialRoomType::FOUNTAIN:   model_name = "spring";       used_name = "spring_dry";        break;
        case SpecialRoomType::SHOP:       model_name = "room_shop";    used_name = "room_shop_used";    break;
        case SpecialRoomType::BLACKSMITH: model_name = "room_forge";   used_name = "room_forge_used";   break;
        case SpecialRoomType::LIBRARY:    model_name = "room_library"; used_name = "room_library_used"; break;
        case SpecialRoomType::GAMBLER:    model_name = "room_gambler"; used_name = "room_gambler_used"; break;
        case SpecialRoomType::SHRINE:     model_name = "room_shrine";  used_name = "room_shrine_used";  break;
        case SpecialRoomType::SECRET:     model_name = "room_secret";  used_name = "room_secret_used";  break;
        default: return;
    }
    auto model = _model_cache().get(sr.triggered ? used_name : model_name);
    if (!model) model = _model_cache().get(model_name);   // 残迹缺失 → 回退未使用态
    if (!model) return;
    const float wx = (float)sr.cx * TILE_SIZE + TILE_SIZE * 0.5f;
    const float wz = (float)sr.cy * TILE_SIZE + TILE_SIZE * 0.5f;
    _append_model(model, {wx, 0, wz}, (float)sr.cy * TILE_SIZE, 0.0f, 26.0f, out);
}

// ── M6-v2a: 挑战传送门 → 竖立脉冲光环 (2D 双层圆的 3D 对应物) ──
// 与 2D 分支 (game_scene._render 2222-2237) 同条件: DUNGEON 入口 / ARENA 返回
// A14: 竞技场返回门的凯旋门装饰 (激活门框 + 两侧火盆立柱 + 挂旗)
static void _emit_return_portal_decor(float px, float pz, std::vector<HD2DDrawItem>& out) {
    if (auto gate = _model_cache().get("room_challenge_gate_active"))
        _append_model(gate, {px, 0, pz}, pz, 0.0f, 30.0f, out);
    for (int side = -1; side <= 1; side += 2) {
        if (auto pillar = _model_cache().get("room_challenge_pillar"))
            _append_model(pillar, {px + (float)side * 46.0f, 0, pz}, pz, 0.0f, 16.0f, out);
        if (auto banner = _model_cache().get("room_challenge_banner"))
            _append_model(banner, {px + (float)side * 30.0f, 20.0f, pz - 14.0f}, pz,
                          0.0f, 12.0f, out);
    }
}

static void _build_portals(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    if (!view.challenge_ctrl) return;   // G12-4: 无挑战系统的场景跳过
    const auto& challenge = *view.challenge_ctrl;
    const GameMap* map = view.game_map;
    if (challenge.phase() == ChallengePhase::PORTAL_ACTIVE && map) {
        for (const auto& sr : map->special_rooms) {
            if (sr.type != SpecialRoomType::CHALLENGE) continue;
            HD2DDrawItem item;
            item.kind = HD2DDrawItem::Kind::PORTAL_RING;
            item.world_pos = {(float)sr.portal_tx * TILE_SIZE + TILE_SIZE * 0.5f, 0,
                              (float)sr.portal_ty * TILE_SIZE + TILE_SIZE * 0.5f};
            item.height = 18.0f;               // 门环半径 (贴地圆心)
            item.size = 0.16f;                 // 环管粗细比例
            item.portal_entry = true;
            out.push_back(item);
            break;                             // 与 2D 同: 只画第一个挑战房
        }
    }
    if (challenge.phase() == ChallengePhase::CLEARED && view.in_challenge_arena &&
        challenge.return_portal_tx() >= 0) {
        const float px = (float)challenge.return_portal_tx() * TILE_SIZE + TILE_SIZE * 0.5f;
        const float pz = (float)challenge.return_portal_ty() * TILE_SIZE + TILE_SIZE * 0.5f;
        HD2DDrawItem item;
        item.kind = HD2DDrawItem::Kind::PORTAL_RING;
        item.world_pos = {px, 0, pz};
        item.height = 18.0f;
        item.size = 0.16f;
        item.portal_entry = false;
        out.push_back(item);
        // A14: 凯旋门 — 返回门也走装饰 (激活门框 + 两侧火盆立柱 + 挂旗)
        _emit_return_portal_decor(px, pz, out);
    }
}

// ── M6-v2b: 投射物 — WARNING 相 (AOE圈/轨迹线) + ACTIVE 相 (发光弹体) ──
// 条件与配色逐条对齐 2D 分支 (game_scene._render 2234-2275)
// ── M6-v2b: 弹体轨迹线 (终点 = 撞墙/寿命终点, 与 2D _preview 同算法) ──
static void _build_trajectory_item(const Projectile& p, const GameMap* map,
                                   Color wc, float fade,
                                   std::vector<HD2DDrawItem>& out) {
    float speed = sqrtf(p.vel.x * p.vel.x + p.vel.y * p.vel.y);
    if (speed < 1.0f) return;
    float ux = p.vel.x / speed, uy = p.vel.y / speed;
    float len = speed * p.lifetime;
    if (map) {
        for (float d = TILE_SIZE; d < len; d += TILE_SIZE) {
            auto [tx, ty] = map->pixel_to_tile(p.pos.x + ux * d, p.pos.y + uy * d);
            if (!map->is_walkable(tx, ty)) { len = d; break; }
        }
    }
    HD2DDrawItem item;
    item.kind = HD2DDrawItem::Kind::TRAJECTORY_LINE;
    item.world_pos = {p.pos.x, 12.0f, p.pos.y};
    item.end_pos = {p.pos.x + ux * len, 12.0f, p.pos.y + uy * len};
    item.tint = wc;
    item.height = fade;
    out.push_back(item);
}

// ── M6-v2b: WARNING 相 (AOE 贴地预警 ring / 点弹轨迹线) ──
static void _build_warning_item(const Projectile& p, const GameMap* map,
                                std::vector<HD2DDrawItem>& out) {
    // WARNING 相: 2D 配色 (红/橙/黄 三级) + 1-fade 递增警示
    float fade = 1.0f - (-p.active_time / p.warning_time);
    Color wc = (p.warning_level >= 2) ? Color{255,40,20,120}
             : (p.warning_level >= 1) ? Color{255,160,30,120}
             : Color{255,200,60,110};
    HD2DDrawItem item;
    item.world_pos = {p.pos.x, 12.0f, p.pos.y};
    item.tint = wc;
    item.height = fade;                       // renderer 递增脉冲
    if (p.warning_radius > 0.0f) {
        item.kind = HD2DDrawItem::Kind::WARNING_RING;
        item.world_pos.y = 0.1f;              // AOE 危险圈贴地
        item.size = p.warning_radius;
        out.push_back(item);
    } else {
        _build_trajectory_item(p, map, wc, fade, out);
    }
}

// ── M6-v2b: ACTIVE 相 (穿透金 / 敌元素色 / 玩家土色; 2D 同源) ──
static void _build_active_item(const Projectile& p, std::vector<HD2DDrawItem>& out) {
    HD2DDrawItem item;
    item.kind = HD2DDrawItem::Kind::PROJECTILE_BODY;
    item.world_pos = {p.pos.x, 12.0f, p.pos.y};
    item.piercing = p.piercing;
    item.element = p.element;
    item.tint = p.owner != 0 ? Color{255, 80, 40, 255}
               : Color{200, 160, 100, 255};
    item.size = 6.0f;
    item.trail_dir = p.vel;                 // M6-v2d: 拖尾方向 (px/s)
    out.push_back(item);
}

static void _build_projectiles(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    const GameMap* map = view.game_map;
    for (const auto& p : view.projectiles) {
        if (!p.alive) continue;
        if (p.active_time < 0.0f) _build_warning_item(p, map, out);
        else _build_active_item(p, out);
    }
}

// ── M6-v2b: 远程武器射程指示环 (玩家 range_indicator_timer 激活时) ──
// NUNCHAKU=双环带 / SPEAR,CROSSBOW=单环 (对齐 2D 2277-2319)
static void _build_range_indicator(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    if (!view.player || view.player->weapon.range_indicator_timer <= 0.0f) return;
    auto wt = view.player->weapon.weapon_type();
    if (wt != WeaponType::SPEAR && wt != WeaponType::CROSSBOW
        && wt != WeaponType::NUNCHAKU) return;
    const auto& r = view.player->entity.rect;
    HD2DDrawItem item;
    item.kind = HD2DDrawItem::Kind::WARNING_RING;
    item.world_pos = {r.x + r.width * 0.5f, 0.1f, r.y + r.height * 0.5f};
    item.tint = {235, 175, 95, 200};                 // 2D 同款暖金
    item.height = view.player->weapon.range_indicator_timer / 0.25f;  // fade
    if (wt == WeaponType::NUNCHAKU) {
        const WeaponDef* def = view.player->weapon.current_def();
        item.size = (def ? def->max_range : 5.0f) * TILE_SIZE;      // 外环
        item.element = (def ? def->min_range : 2.0f) * TILE_SIZE;    // 内环(复用)
    } else {
        item.size = view.player->weapon.range_indicator_px;
        item.element = -1.0f;                        // -1 = 单环
    }
    out.push_back(item);
}

// ── M6-v2b: Boss 技能预警子步骤 (G42: 从 86 行拆出, 每技能一个助手) ──

// 朝玩家扇形的公共朝向角。返回 false = 无玩家, 调用方须跳过。
// ★ 原实现的两个扇形预警都带 `&& view.player` 条件, 抽出来后必须用返回值
//   保留该语义 — 不能退化成"角度给 0 也照画", 否则玩家丢失时会多出预警。
static bool _angle_to_player(Vector3 from, const hd2d::SceneView& view,
                             float& out_angle) {
    if (!view.player) return false;
    const auto& pr = view.player->entity.rect;
    out_angle = atan2f(pr.y + pr.height * 0.5f - from.z,
                       pr.x + pr.width * 0.5f - from.x);
    return true;
}

// 弹幕: 每颗在飞 shot → 轨迹线; 蓄力期 → 风扇形预警
static void _build_barrage_warning(BossAI* bai, Vector3 bpos,
                                   const hd2d::SceneView& view,
                                   std::vector<HD2DDrawItem>& out) {
    auto* sk = bai->barrage_skill();
    if (!sk) return;
    for (const auto& s : sk->shots) {
        if (s.life <= 0.0f) continue;
        float speed = sqrtf(s.vx * s.vx + s.vy * s.vy);
        if (speed < 1.0f) continue;
        HD2DDrawItem item;
        item.kind = HD2DDrawItem::Kind::TRAJECTORY_LINE;
        item.world_pos = {s.x, 10.0f, s.y};
        item.end_pos = {s.x + s.vx / speed * 60.0f, 10.0f,
                        s.y + s.vy / speed * 60.0f};
        item.tint = {255, 120, 60, 130};
        item.height = 1.0f;
        out.push_back(item);
    }
    // 蓄力期: 风扇形预警 (朝玩家; half=spread/2; 无玩家则跳过)
    float ang = 0.0f;
    if (sk->windup_left > 0.0f && _angle_to_player(bpos, view, ang)) {
        HD2DDrawItem item;
        item.kind = HD2DDrawItem::Kind::CONE_FAN;
        item.world_pos = bpos;
        item.size = 110.0f;
        item.fan_angle = ang;
        item.fan_half_deg = sk->spread_deg * 0.5f;
        item.tint = {255, 160, 40, 150};
        out.push_back(item);
    }
}

// 扇形斩: 蓄力期面预警 (对齐 2D cone_skill().draw windup)
static void _build_cone_warning(BossAI* bai, Vector3 bpos,
                                const hd2d::SceneView& view,
                                std::vector<HD2DDrawItem>& out) {
    auto* sk = bai->cone_skill();
    if (!sk || sk->windup_left <= 0.0f) return;
    float ang = 0.0f;
    if (!_angle_to_player(bpos, view, ang)) return;
    HD2DDrawItem item;
    item.kind = HD2DDrawItem::Kind::CONE_FAN;
    item.world_pos = bpos;
    item.size = sk->reach;
    item.fan_angle = ang;
    item.fan_half_deg = sk->half_angle;
    item.tint = {255, 60, 40, 160};
    out.push_back(item);
}

// 瞬移: 蓄力期落点圈 (2D BlinkSkill::draw pending 位置)
static void _build_blink_warning(BossAI* bai,
                                 std::vector<HD2DDrawItem>& out) {
    auto* sk = bai->blink_skill();
    if (!sk || sk->windup_left <= 0.0f) return;
    HD2DDrawItem item;
    item.kind = HD2DDrawItem::Kind::WARNING_RING;
    item.world_pos = {sk->pending_x, 0.1f, sk->pending_y};
    item.size = 16.0f;
    item.tint = {180, 120, 255, 170};
    item.height = 1.0f;             // fade=1
    item.element = -1.0f;
    out.push_back(item);
}

// 旋风: 蓄力白环 / 旋转期紫圈 (半径 = 范围 2.2 tile)
static void _build_whirlwind_warning(BossAI* bai, Vector3 bpos,
                                     std::vector<HD2DDrawItem>& out) {
    auto* sk = bai->whirlwind_skill();
    if (!sk) return;
    if (sk->windup_left <= 0.0f && sk->spin_duration <= 0.0f) return;
    bool spinning = sk->spin_duration > 0.0f;
    HD2DDrawItem item;
    item.kind = HD2DDrawItem::Kind::WARNING_RING;
    item.world_pos = bpos;
    item.world_pos.y = 0.1f;
    item.size = spinning ? 80.0f : 70.0f;
    item.tint = spinning ? Color{170, 90, 255, 170}
                         : Color{240, 240, 255, 170};
    item.height = 1.0f;
    item.element = -1.0f;
    out.push_back(item);
}

// ── M6-v2b: Boss 技能预警 — 弹幕弹道/扇形面/瞬移落点/旋风圈 (只读 BossAI) ──
// 条件对齐 2D 分支 (game_scene._render 2754-2762: is_boss && ai)
static void _build_boss_skill_warnings(const hd2d::SceneView& view,
                                       std::vector<HD2DDrawItem>& out) {
    if (!view.monsters) return;   // G12-4: 无怪物集合的场景跳过
    for (auto& m : *view.monsters) {
        if (!m || !m->is_boss || !m->ai || !m->combat.is_alive) continue;
        auto* bai = dynamic_cast<BossAI*>(m->ai);
        if (!bai) continue;
        const auto& r = m->entity.rect;
        Vector3 bpos = {r.x + r.width * 0.5f, 0, r.y + r.height * 0.5f};
        _build_barrage_warning(bai, bpos, view, out);
        _build_cone_warning(bai, bpos, view, out);
        _build_blink_warning(bai, out);
        _build_whirlwind_warning(bai, bpos, out);
    }
}

// ── M6-v2b: Boss 战场危险区 — 岩浆/影墙/虚空 贴地危险圈 (2D arena.draw 同源) ──
static void _build_danger_zones(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    if (!view.boss_ctrl) return;   // G12-4: 无 Boss 系统的场景跳过
    for (const auto& z : view.boss_ctrl->arena.zones()) {
        HD2DDrawItem item;
        item.kind = HD2DDrawItem::Kind::WARNING_RING;
        item.world_pos = {z.world_x, 0.1f, z.world_y};
        item.size = z.radius;
        // 警戒期=橙黄脉冲 / 激活期=红; 2D is_warning 同条件
        item.tint = z.is_warning() ? z.warn_color : z.active_color;
        item.height = z.is_warning() ? 0.7f : 1.0f;   // fade
        item.element = -1.0f;                          // 单环
        out.push_back(item);
    }
}

// ── M6-v2b: 弱点光环 (F10.2 pulse ring) + Tank 守护连线 (2D 2743-2781 同源) ──
static void _build_monster_overlays(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    if (!view.monsters) return;   // G12-4: 无怪物集合的场景跳过
    for (auto& m : *view.monsters) {
        if (!m || !m->combat.is_alive) continue;
        const auto& r = m->entity.rect;
        Vector3 c = {r.x + r.width * 0.5f, 0, r.y + r.height * 0.5f};
        // F10.2: 弱点脉冲环 (橙)
        if (m->is_weak_point) {
            HD2DDrawItem item;
            item.kind = HD2DDrawItem::Kind::WARNING_RING;
            item.world_pos = {c.x, 0.1f, c.z};
            item.size = 14.0f;
            item.tint = {255, 120, 30, 180};
            item.height = 1.0f;
            item.element = -1.0f;
            out.push_back(item);
        }
        // D2 Step4: Tank 守护连线 (淡蓝; 前排 → 保护目标)
        if (m->ai && m->team_role == TeamRole::FRONTLINE && m->ai->_protect_target) {
            auto* t = m->ai->_protect_target;
            HD2DDrawItem item;
            item.kind = HD2DDrawItem::Kind::ENTITY_LINK;
            item.world_pos = {c.x, 10.0f, c.z};
            const auto& tr = t->entity.rect;
            item.end_pos = {tr.x + tr.width * 0.5f, 10.0f, tr.y + tr.height * 0.5f};
            item.tint = {60, 140, 255, 100};
            out.push_back(item);
        }
    }
}

// ── A2.1: 氛围粒子 → 群系性格微光 (dust 尘埃 / ember 余烬 / firefly 幽光) ──
// 数据仍与 2D 共享 AmbientLayer (零逻辑改动); 本层只做"观感"翻译:
// 高度分层 + 风格摆动脉络全部用 GetTime 与 spawn 稳定字段推相位
// (与 v2a 呼吸帧同源, 非随机; sim 无头不跑本层, 不触 RNG 红线)
// A2.2: 风格优先读 biomes.json ambient.style (数据驱动), 缺省按 id 回退
static MoteStyle _mote_style_for_floor(int floor) {
    const BiomeDef* b = get_biome_for_floor(floor);
    if (!b) return MoteStyle::DUST;
    if (b->id == "ash_volcano") return MoteStyle::EMBER;
    if (b->id == "void_abyss")  return MoteStyle::FIREFLY;
    return MoteStyle::DUST;
}

static MoteStyle _mote_style_from_cfg(const AmbientCfg& cfg, int floor) {
    if (cfg.style == "ember")   return MoteStyle::EMBER;
    if (cfg.style == "firefly") return MoteStyle::FIREFLY;
    if (cfg.style == "dust")    return MoteStyle::DUST;
    return _mote_style_for_floor(floor);
}

// 稳定相位源: vx/size 在同一次 spawn 生命周期内不变 → 哈希成 [0,2π)
static float _mote_phase(const AmbientParticle& p) {
    unsigned int hx = (unsigned int)(int)(p.vx * 4096.0f);
    unsigned int hs = (unsigned int)(int)(p.size * 1000.0f);
    return (float)((hx ^ (hs * 2654435761u)) & 0xFFFFu) / 65535.0f * 6.28318f;
}

// 风格运动参数 (偏移/高度/尺寸倍率/脉搏) — 纯三角函数, 无状态无随机
struct MoteMotion { float dx, y, dz, size_mul, pulse; };

static MoteMotion _mote_motion(const MoteStyle style, float t, float ph,
                               float fade) {
    MoteMotion m{0.0f, 0.0f, 0.0f, 1.0f, 1.0f};
    switch (style) {
    case MoteStyle::DUST:                              // 尘埃: 贴地慢摆, 弱闪
        m.y = 4.0f + 16.0f * (1.0f - fade);
        m.dx = sinf(t * 0.7f + ph) * 2.0f;
        m.dz = cosf(t * 0.5f + ph) * 1.5f;
        m.size_mul = 0.9f;
        m.pulse = 0.55f + 0.2f * sinf(t * 1.3f + ph * 2.0f);
        break;
    case MoteStyle::EMBER:                             // 余烬: 急升蜿蜒, 熄灭渐暗
        m.y = 8.0f + 64.0f * (1.0f - fade);
        m.dx = sinf(t * 2.2f + ph) * 3.5f;
        m.dz = cosf(t * 1.8f + ph * 1.3f) * 2.5f;
        m.size_mul = 0.8f;
        m.pulse = fade * (0.6f + 0.4f * sinf(t * 6.0f + ph));
        break;
    case MoteStyle::FIREFLY: {                         // 幽光: 悬浮 bob, 强明灭
        m.y = 30.0f + 15.0f * sinf(t * 0.8f + ph);
        m.dz = sinf(t * 0.45f + ph * 1.7f) * 6.0f;
        m.size_mul = 1.15f;
        float blink = 0.5f + 0.5f * sinf(t * 2.4f + ph);
        m.pulse = 0.3f + 0.7f * blink * blink;
        break;
    }
    }
    return m;
}

static void _build_ambient(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    if (!view.ambient_layer) return;   // G12-4: 无氛围层的场景 (如教程) 跳过
    const auto& ambient = *view.ambient_layer;
    const auto& cfg = ambient.config();
    const MoteStyle style = _mote_style_from_cfg(cfg, view.current_floor);
    // A2.2: 群系粒子贴图 (缺失→id=0→renderer 程序化软光回退)
    Texture2D mote_tex = cfg.texture.empty()
        ? Texture2D{} : ResourceManager::inst().load_texture(cfg.texture.c_str());
    const float t = (float)HD2DRenderer::inst().anim_time();
    for (const auto& p : ambient.particles()) {
        if (p.life <= 0.0f) continue;
        const float fade = p.life / p.max_life;            // 1→0 生命比
        const MoteMotion m = _mote_motion(style, t, _mote_phase(p), fade);
        HD2DDrawItem item;
        item.kind = HD2DDrawItem::Kind::AMBIENT_MOTE;
        item.mote_style = style;
        item.texture = mote_tex;
        item.size = p.size * 2.0f * m.size_mul;            // 半径→直径感
        item.world_pos = {p.x + m.dx, m.y, p.y + m.dz};
        item.tint = cfg.color;
        item.height = fade;                                // 信息保留 (渲染端已含)
        // 首尾渐隐包络 (与 2D draw 同式) × 风格脉搏
        float env = std::min(1.0f, fade * 2.0f)
                  * std::min(1.0f, (p.max_life - p.life) * 2.0f + 0.3f);
        int a = (int)((float)p.alpha * env * m.pulse);
        item.tint.a = (unsigned char)(a > 255 ? 255 : (a < 0 ? 0 : a));
        out.push_back(item);
    }
}

// M6-n N1: 脚印 — 复用 2D 版 GameMap::_footsteps 数据，HD2D 表现层贴地 decal
static void _build_footsteps(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out) {
    const GameMap* map = view.game_map;
    if (!map) return;
    const auto* fs_arr = map->get_footsteps();
    int head = map->get_footstep_head();
    int max_steps = map->get_footstep_max();

    for (int i = 0; i < max_steps; i++) {
        const auto& fs = fs_arr[i];
        if (fs.life <= 0.0f) continue;           // 生命周期结束
        if (!map->isExplored(fs.tx, fs.ty)) continue;  // 未探索不显示

        HD2DDrawItem item;
        item.kind = HD2DDrawItem::Kind::FLOOR_DECAL;
        item.world_pos = {
            (float)fs.tx * TILE_SIZE + TILE_SIZE * 0.5f,
            0.10f,                                  // 高于地板+decal，避免 z-fight
            (float)fs.ty * TILE_SIZE + TILE_SIZE * 0.5f
        };
        item.size = TILE_SIZE * 0.55f;              // 脚印尺寸 (椭圆短轴)
        // alpha = life / 2.5s × 140 (提高可见度，暗色地板上清晰)
        float fade = fs.life / 2.5f;
        item.tint = {220, 200, 130, (unsigned char)(140.0f * fade)};
        item.texture = {};                          // 纯色椭圆 (2D 版回退方案)
        item.tex_src = {};
        out.push_back(item);
    }
}

void build_scene(const hd2d::SceneView& view, std::vector<HD2DDrawItem>& out_items,
                 bool part_color_ready) {
    _build_terrain(view, out_items);
    _build_footsteps(view, out_items);
    _build_entities(view, out_items, part_color_ready);
    _build_effects(view, out_items);
    _build_ground_items(view, out_items);   // M6-v2a
    _build_arena_objects(view, out_items);  // M6-k
    _build_special_rooms(view, out_items);   // M6-v2h
    _build_npcs(view, out_items);           // M6-v2a
    _build_portals(view, out_items);        // M6-v2a
    _build_projectiles(view, out_items);    // M6-v2b
    _build_range_indicator(view, out_items);// M6-v2b
    _build_boss_skill_warnings(view, out_items);  // M6-v2b
    _build_danger_zones(view, out_items);         // M6-v2b
    _build_monster_overlays(view, out_items);     // M6-v2b
    _build_ambient(view, out_items);              // M6-v2e
}

} // namespace hd2d
