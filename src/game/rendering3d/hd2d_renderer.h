#pragma once
#include "raylib.h"
#include "hd2d_part_geometry.h"
#include "hd2d_scene_view.h"     // G12-4: 只读场景视图 (解耦 GameScene)
#include "model_cache.h"         // A14: 真 3D 模型资产
#include <vector>
#include <memory>

class GameMap;
struct HD2DDrawItem;

namespace Game {
class WeatherSystem;
enum class WeatherType;   // G42: _draw_weather_particle 参数
}

// ============================================================
// M6-HD2D: HD-2D 渲染器 — 2D 逻辑层不动, 3D 表现层切片
// 设计约束 (P1-C8 教训, 必须遵守):
//   1. 本模块只读 SceneView 快照 (G12-4), 绝不写 gameplay 状态
//   2. 视觉随机只吃 visual_rng (RNG-001/002 红线)
//   3. sim 无头模式不初始化 3D (main.cpp 已保证)
//   4. 切换开关 g_hd2d_mode: true 走本渲染器, false 走原 2D 路径
// ============================================================

// A2.1: 氛围粒子群系性格 (纯渲染语义, 不进 gameplay)
enum class MoteStyle : int { DUST = 0, EMBER = 1, FIREFLY = 2 };

// A21: 世界坐标投影 → 逻辑 RT 坐标的视口归一化。
// GetWorldToScreen 按当前 viewport (DPI 缩放后可能是 1440x960) 返回像素,
// 但 HUD/世界标签绘制在 960x640 逻辑 RT 里; 不缩放会让提示飘到右下角。
// proj: GetWorldToScreen 结果; vp_w/vp_h: 当前 viewport; target_w/target_h: 逻辑 RT 尺寸。
Vector2 logical_screen_coord(Vector2 proj, float vp_w, float vp_h,
                             float target_w, float target_h);

// A21-fix: 模型世界变换 = 局部旋转/缩放 → 再平移到 world_pos。
// raylib 的 MatrixMultiply(A,B) 是「先 A 后 B」的行向量约定, 因此
// 平移必须写在最右边; 原来的 MatrixMultiply(translate, rotate) 会
// 让物品先平移再绕世界原点旋转 → 随机散摆 yaw 把掉落物甩出地图。
Matrix model_world_transform(Vector3 world_pos, float yaw_deg,
                              float scale = 1.0f);

// 一帧的 3D 绘制项 (由 HD2DSceneBuilder 从只读场景视图提取)
struct HD2DDrawItem {
    enum class Kind { FLOOR_TILE, WALL_BLOCK, ENTITY_BILLBOARD, FX_QUAD,
                      PORTAL_RING,                    // M6-v2a: 挑战传送门竖立光环
                      PROJECTILE_BODY, WARNING_RING, TRAJECTORY_LINE,  // M6-v2b
                      CONE_FAN, ENTITY_LINK,          // M6-v2b: 扇形/实体连线
                      AMBIENT_MOTE,                   // M6-v2e: 氛围粒子微光点
                      DOOR_PANEL, ROOM_ICON,         // M6-v2h: 门/特殊房间图标
                      FLOOR_DECAL,                   // M6-j: 地板装饰贴片
                      STAIR_STEP,                    // N5: 楼梯 3D 立方
                      FX_PARTICLE,                   // A10: 3D 粒子
                      FX_RING_3D,                    // A10: 3D 光环
                      FX_BEAM_3D,                    // A10: 3D 光束
                      FX_EXPLOSION_3D,            // A10: 3D 爆炸
                      FX_ARC_3D,                  // P3-combo: 按真实判定几何绘制的攻击弧
                      MODEL3D };                   // A14: 真 3D 模型 (NPC/道具低模)
    Kind kind = Kind::FLOOR_TILE;
    int tile_x = 0;                 // 世界 tile 坐标 (32px/格)
    int tile_y = 0;
    Vector3 world_pos = {0, 0, 0};  // 3D 位置 (世界坐标直转, y=高度)
    float size = 32.0f;            // billboard 宽 / tile 边长 / ring 半径
    float height = 32.0f;          // 墙高 / 门环半径 / line 终点偏移
    Color tint = WHITE;
    Color top_tint = {};           // A3.2-fix2: 顶面色调映射 (a=0 → 渲染器回退 tint×1.1)
    float scale_w = 1.0f, scale_h = 1.0f;  // B3: billboard 形变 (1,1 = 原行为)
    Texture2D texture = {};        // billboard/地板贴图 (0 = 纯色)
    Rectangle tex_src = {};        // 贴图源矩形 (帧动画)
    bool flip_x = false;
    float sort_y = 0.0f;           // billboard 深度排序键 (世界 y)
    bool portal_entry = true;      // PORTAL_RING: 入口(蓝)/返回(绿)
    // ── M6-v2b: 投射物/预警/轨迹 附加数据 ──
    Vector3 end_pos = {0, 0, 0};   // TRAJECTORY_LINE 终点
    bool piercing = false;         // PROJECTILE_BODY: 穿透弹(金光/拖尾加长)
    int element = 0;               // PROJECTILE_BODY: 元素色 (0无/1火/2冰)
    // ── M6-v2b: Boss 扇形预警 (CONE_FAN) ──
    float fan_angle = 0.0f;        // 朝向 (弧度; x/z 平面)
    float fan_half_deg = 45.0f;    // 半角 (度)
    // ── P3-combo: 攻击弧真实判定几何 (FX_ARC_3D) ──
    int fx_shape = 0;              // HitShape: 1=SECTOR 2=RECTANGLE 3=CAPSULE
    float fx_width = 0.0f;         // SECTOR=半角(度) / RECTANGLE=全宽 / CAPSULE=半径 (px)
    bool is_lava = false;          // M6-v2c: FLOOR_TILE 为 LAVA → 岩浆 shader
    Vector2 trail_dir = {0, 0};   // M6-v2d: PROJECTILE_BODY 速度向量 px/s (拖尾)
    int door_state = 0;           // M6-v2h: DOOR_PANEL 四态 (DoorState 枚举值)
    int door_axis = 0;            // M6-n: 门朝向 0=贴东西墙(面板朝±Z) 1=贴南北墙(朝±X)
    bool outline = false;         // M6-n: 实体描边 (玩家/怪; 4向偏移深色底)
    bool pro_mode = false;
    Mesh voxel_mesh = {};          // A13: 体素网格 (vertexCount>0 时替代纸偶四边形; 借用不释放)
    float rot_deg = 0.0f;
    float facing_yaw = 0.0f;   // A16-Player: 朝向 (绕广告牌 up 轴; 0=下/朝相机, 90=右, -90=左, 180=上)
    float swing_yaw = 0.0f;    // A17-Monster: 摆动轴专用 yaw (解耦转身; 玩家=facing_yaw, 怪物=位移方向)
    bool swing_side = false;   // A16-Player: 肢体摆动轴随朝向 (前后移动前后摆; 否则左右摆)
    Vector2 pivot_uv_px = {0, 0};
    Vector2 part_offset = {0, 0};
    float blob_width = 0.0f;
    MoteStyle mote_style = MoteStyle::DUST;  // A2.1: AMBIENT_MOTE 群系性格
    // ── A14: 真 3D 模型 (低模硬表面) ──
    std::shared_ptr<ModelAsset> model;  // MODEL3D: 已上传网格 (空 = 走纸片回退)
    float model_yaw = 0.0f;             // 模型朝向 (度, 绕 Y)
    float model_scale = 1.0f;
    // ── A20-Terrain: 雕饰地形 3D 替代件 ──
    // 主 tile (WALL_BLOCK/FLOOR_TILE/DOOR_PANEL) 保留其 kind 与全部副作用
    // (LAVA/特殊房间/门态/fog), 仅当此字段非空时跳过自身几何绘制;
    // 另有一个同位置 MODEL3D 件负责画精细雕饰网格。
    bool terrain_replaced = false;
    std::shared_ptr<ModelAsset> terrain_model;  // 雕饰网格 (与 MODEL3D 件共享)
};

// 单房间切片: 960x640 目标 → 3D 透视相机 + 地形 + billboard
class HD2DRenderer {
public:
    static HD2DRenderer& inst();

    // 生命周期 (首次 --hd2d 启动时懒初始化; 失败则回退 2D)
    bool ensure_init(int target_w, int target_h);
    void shutdown();
    bool is_ready() const { return _ready; }

    // 主入口: 用只读场景视图构建绘制列表并渲染一帧
    // (内部: clear → 相机 → 场景构建 → 绘制 → 后处理回 2D target)
    void render_frame(const hd2d::SceneView& view);

    // M6-v2a: 世界坐标 → 屏幕坐标投影 (名字标签/E 气泡等屏幕空间 UI 用;
    // 相机每帧 render_frame 后有效; 投影失败返回 {-1,-1})
    Vector2 world_to_screen(Vector3 world_pos, float y_offset = 0.0f) const;

    // M6-v2e: 3D 相机 shake (2D shake_offset 同源值; x/y 世界偏移)
    // 使用当前值渲染，目标值每帧 lerp 接近，避免硬切抖动
    void set_camera_shake(float offset_x, float offset_y) {
        _shake_target = {offset_x, 0.0f, offset_y};
    }

    // G39: 翻滚 FOV 拉伸 (速度感) — 传本次要叠加的 FOV 角度 (调用方已映射+clamp)
    // 由调用方每帧刷新: 非翻滚状态传 0, 渲染器自行平滑起落
    void set_camera_dash(float fov_degrees) {
        _dash_fov_deg = fov_degrees;
    }

    // G40: 流派视野偏移 (BuildTheme::camera.zoom_offset, 此前死数据)
    // 小数比例: -0.05=拉远(暗影) / +0.03=拉近(狂战); 每帧刷新
    void set_camera_zoom(float fractional) {
        _zoom_offset = fractional;
    }

    // G43: 渲染动画时间源 — 渲染路径原先 13 处直调 GetTime() (熔岩 shader/
    // 传送门脉冲/特效脉冲/动画帧), 使每次运行的截图都不同, 渲染改动无法做
    // 逐字节回归。统一走 anim_time(): 默认返回 GetTime(), 取证模式下由
    // set_anim_time_override() 钉死 (--render-seed)。时间语义不变, 只是可固定。
    float anim_time() const {
        return _anim_time_override >= 0.0f ? _anim_time_override : GetTime();
    }
    void set_anim_time_override(float t) { _anim_time_override = t; }

private:
    static Vector3 lerp_vec3(Vector3 a, Vector3 b, float t) {
        return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    }

    HD2DRenderer() = default;
    bool _ready = false;
    int _target_w = 960;
    int _target_h = 640;

    Camera3D _camera = {};
    Vector3 _camera_focus = {0, 0, 0};
    Vector3 _shake_target = {0, 0, 0};
    Vector3 _shake_offset = {0, 0, 0};  // M6-v2e: 3D 相机 shake (帧内渲染值)
    float _fov_pulse = 0.0f;       // 3D 手感: 震幅驱动的 FOV 冲击量 (0=无, 0.06=最怼脸)
    // G43: <0 = 未覆写 (走墙钟); >=0 = 取证钉死值
    float _anim_time_override = -1.0f;
    float _dash_fov_deg = 0.0f;        // 翻滚 FOV 拉伸目标 (角度; 0=无)
    float _dash_fov_current = 0.0f;    // 翻滚 FOV 拉伸当前值 (平滑后)
    float _zoom_offset = 0.0f;         // G40: 流派视野偏移 (小数比例; 暗影-0.05/狂战+0.03)
    float _camera_yaw = 0.0f;       // 观察朝向 (切片固定 45° 俯角)

    // 场景数据缓存
    std::vector<HD2DDrawItem> _draw_items;

    // G42: _draw_scene 单趟分类桶 — 原实现按 kind 分 13 趟遍历 _draw_items
    // (实测 274 项 × 13 = 3562 次迭代/帧, 而每项只命中一个 kind)。
    // 改为单趟分类后按原顺序逐桶画, 保序不变; 指针桶避免拷贝绘制项。
    // 每帧 clear + 复用容量, 不产生堆分配抖动。
    std::vector<const HD2DDrawItem*> _decal_buf;
    std::vector<const HD2DDrawItem*> _stair_buf;
    std::vector<const HD2DDrawItem*> _telegraph_buf;
    std::vector<const HD2DDrawItem*> _link_buf;
    std::vector<const HD2DDrawItem*> _portal_buf;
    std::vector<const HD2DDrawItem*> _door_buf;
    std::vector<const HD2DDrawItem*> _icon_buf;
    std::vector<const HD2DDrawItem*> _projectile_buf;
    std::vector<const HD2DDrawItem*> _billboard_buf;
    // G42: 特效/地形桶 — 原 _draw_fx_pass 4 趟 + _draw_terrain_pass 3 趟,
    // 与 _draw_scene 同样的浪费。一并收进单趟分类。
    std::vector<const HD2DDrawItem*> _fx_quad_buf;
    std::vector<const HD2DDrawItem*> _fx_ring_buf;
    std::vector<const HD2DDrawItem*> _fx_arc_buf;   // P3-combo: 真实判定形状攻击弧
    std::vector<const HD2DDrawItem*> _fx_beam_buf;
    std::vector<const HD2DDrawItem*> _fx_explosion_buf;
    std::vector<const HD2DDrawItem*> _lava_floor_buf;
    std::vector<const HD2DDrawItem*> _floor_buf;
    std::vector<const HD2DDrawItem*> _wall_buf;
    // G42: 最后两处"遍历找单一种类" — 氛围粒子与 FX 粒子批
    std::vector<const HD2DDrawItem*> _ambient_mote_buf;
    std::vector<const HD2DDrawItem*> _fx_particle_buf;
    std::vector<const HD2DDrawItem*> _model_buf;   // A14: 真 3D 模型桶

    // 切片内简单光照 (无 shader 依赖版: 环境光 + 方向光)
    Vector3 _light_dir = {0.35f, -1.0f, 0.25f};

    // ── M6-v2c: 地形 shader (距离雾/岩浆) + blob shadow 纹理 ──
    Shader _fog_shader = {};        // 地形 shader (雾+阴影+点光; 失败→回退默认)
    Shader _lava_shader = {};       // 岩浆动画 (失败→回退纯色 tile)
    bool _fog_ok = false;
    bool _lava_ok = false;
    Texture2D _blob_shadow_tex = {};// 径向渐变阴影贴图 (billboard 脚下)
    Texture2D _mote_glow_tex = {};  // A2.1: 氛围粒子软光 billboard 贴图
    int _lava_time_loc = -1;        // 岩浆 uTime uniform 位置缓存
    int _fog_viewpos_loc = -1;      // 雾 uniforms 位置缓存
    int _fog_color_loc = -1;
    int _fog_start_loc = -1;
    int _fog_end_loc = -1;
    // ── M6-v2e: 阴影/点光 uniforms (地形 shader) ──
    int _shadow_map_loc = -1;        // shadowMap sampler
    int _shadow_mvp_loc = -1;        // lightViewProj
    int _shadow_on_loc = -1;         // shadowEnabled
    int _shadow_texel_loc = -1;      // shadowTexel (PCF 步长)
    int _shadow_bias_loc = -1;       // shadowBias
    int _pl_count_loc = -1;          // 点光源 count
    int _pl_pos_loc = -1;            // 点光源 pos[8]
    int _pl_color_loc = -1;           // 点光源 color[8]
    int _pl_range_loc = -1;          // 点光源 range[8]
    // ── A1.1: 3D-aware billboard 真轮廓 (alpha-mask 描边 shader) ──
    Shader _outline_shader = {};     // hd2d_billboard_outline (失败→回退 4 向偏移)
    bool _outline_ok = false;
    hd2d::PartColorShader _part_color;
    int _outline_off_loc = -1;       // uTexelOffset (世界宽→屏幕 clamp→UV)
    int _outline_color_loc = -1;     // uOutlineColor
    int _outline_thresh_loc = -1;    // uAlphaThreshold
    // A3: 实体接收阴影 (与地形同字段名 sampler/mat/参数, loc 独立)
    int _out_shadow_map_loc = -1;
    int _out_shadow_mvp_loc = -1;
    int _out_shadow_on_loc = -1;
    int _out_shadow_texel_loc = -1;
    int _out_shadow_bias_loc = -1;
    float _px_per_world = 1.56f;     // 每帧：相机距离/FOV → 世界单位屏幕像素数
    // ── M6-v2g: bloom 三档手调 preset (监狱/深渊/火山) ──
    static void _apply_bloom_biome_preset(const GameMap* map);

    void _setup_camera();
    void _update_camera_focus(const hd2d::SceneView& view);  // 聚焦/屏震/Boss 运镜
    void _position_camera();                       // 由焦点推出相机位姿
    void _apply_camera_fov(float fov_scale);  // 打击冲击 + 翻滚拉伸 → 本帧 FOV
    void _classify_draw_items();   // G42: 单趟分发 _draw_items 到各图层桶
    // G42: 天气渲染拆分 (原 _draw_weather_particles 47 行)
    void _draw_weather_particle(Game::WeatherType type, Vector3 pos,
                                float size, Color color);
    void _draw_weather_ground(Game::WeatherSystem& weather);
    void _load_terrain_shaders();   // v2c: 雾/岩浆 shader 懒加载+缓存 loc
    void _load_outline_shader();    // A1.1: billboard 真轮廓 shader
    void _update_px_per_world();    // A1.1: 每帧世界单位→屏幕像素比例换算
    void _cache_v2e_uniform_locs(); // v2e: 阴影/点光 uniform 位置
    void _make_blob_shadow_tex();   // v2c: 径向渐变程序纹理
    void _make_mote_glow_tex();     // A2.1: 软光程序纹理 (additive 粒子)
    void _upload_fog_uniforms();    // v2c: 视点+雾色 → 地形 shader
    void _upload_shadow_uniforms(); // v2e: 光矩阵/深度纹理/参数 → 地形 shader
    void _upload_shadow_to(Shader sh, int map_loc, int mvp_loc, int on_loc,
                           int texel_loc, int bias_loc);  // A3: 共用体
    void _upload_point_lights();    // v2e: LAVA tile+玩家暖光 → uniform
    void _draw_scene();              // (相机已由 render_frame 定位)
    void _draw_terrain_pass();      // v2c: 地形批 (雾 shader 包裹/岩浆分流)
    void _draw_floor_tile(const HD2DDrawItem& item);
    void _draw_wall_block(const HD2DDrawItem& item);
    void _wall_quad(float u0, float u1, float v0, float v1,
                    Vector3 pos, float e, float h);   // M6-v2a: 墙体贴图侧面
    void _wall_top_quad(float u0, float u1, float v0, float v1,
                        Vector3 pos, float e, float h, Color tint);  // A3.2: 同贴图顶面
    void _draw_billboard(const HD2DDrawItem& item);
    void _draw_model(const HD2DDrawItem& item);   // A14: 真 3D 模型 (顶点色网格)
    void _draw_outline_fallback(const HD2DDrawItem& item, const Rectangle& src,
                                Vector3 pos, float w, float h);
    void _draw_billboard_outline(const HD2DDrawItem& item, const Rectangle& src,
                                 Vector3 pos, float w, float h);  // A1.1
    void _draw_blob_shadow(Vector3 pos, float w);   // M6-v2c: 接地阴影
    void _draw_fx_quad(const HD2DDrawItem& item);
    void _draw_fx_particles_batch();         // G5.5: 3D 粒子单批 (替逐颗 DrawSphere)
    void _draw_fx_ring_3d(const HD2DDrawItem& item);     // A10: 3D 光环
    void _draw_fx_arc_3d(const HD2DDrawItem& item);      // P3-combo: 真实判定形状攻击弧
    void _draw_fx_beam_3d(const HD2DDrawItem& item);     // A10: 3D 光束
    void _draw_fx_explosion_3d(const HD2DDrawItem& item); // A10: 3D 爆炸
    void _draw_weather_particles(class Game::WeatherSystem& weather);  // 天气粒子
    void _draw_portal_ring(const HD2DDrawItem& item);   // M6-v2a: 挑战传送门
    void _draw_door_panel(const HD2DDrawItem& item);    // M6-v2h: 门 (四态)
    void _draw_lock_badge(Vector3 pos, float door_h);  // M6-v2h: 锁徽记
    void _draw_room_icon(const HD2DDrawItem& item);     // M6-v2h: 房间图标
    void _draw_floor_decal(const HD2DDrawItem& item);   // M6-j: 地板装饰
    void _draw_stair_step(const HD2DDrawItem& item);    // N5: 楼梯立方
    void _draw_projectile_body(const HD2DDrawItem& item);  // M6-v2b
    void _draw_projectile_trail(const HD2DDrawItem& item, Color c);  // M6-v2d
    void _draw_warning_ring(const HD2DDrawItem& item);     // M6-v2b: 贴地预警/射程环
    void _draw_trajectory_line(const HD2DDrawItem& item);  // M6-v2b
    void _draw_cone_fan(const HD2DDrawItem& item);          // M6-v2b: Boss 扇形预警
    void _draw_entity_link(const HD2DDrawItem& item);       // M6-v2b: 实体连线
    void _draw_fx_pass();              // G5.5: FX 特效层 (粒子单批 + 视锥体裁剪)
    void _draw_ambient_batch();     // A2.1: 氛围粒子单批软光 (替 M6-v2e 逐颗球)
    bool _ambient_billboard_basis(Vector3& right, Vector3& up) const;  // A2.1
    void _apply_post_processing(const hd2d::SceneView& view);

    HD2DRenderer(const HD2DRenderer&) = delete;
    HD2DRenderer& operator=(const HD2DRenderer&) = delete;
};

// 全局开关 (main.cpp --hd2d 设置; 默认 false = 原 2D 路径)
extern bool g_hd2d_mode;
