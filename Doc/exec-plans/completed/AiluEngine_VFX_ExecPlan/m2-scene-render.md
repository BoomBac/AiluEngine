# M2 — Scene Integration / Playback / Particle Rendering

## Purpose / Scope

把 M1 的独立模拟接入真实场景和现有渲染管线，交付可播放、可保存、可在多 View 正确显示的 CPU 粒子。实现 Billboard、Stretched Billboard、Flipbook、Soft Particle、HDR/Alpha/Additive/Premultiplied Alpha。GPU 仅承担普通图形渲染，不执行粒子模拟。

## Baseline / Relevant Files

`Scene.cpp` 的 Register/Update/LateUpdate/clone/PIE；`Component.h`、`Entity.h`、`EntitySerializer.h`、`TransformSystem.h`；`Renderer.cpp::CollectViewPasses`、`RenderPipeline.cpp`、`RenderFeature.h`、`SpriteRenderFeature.*`、`SpriteRenderPass.*`、`SpriteBatcher.*`、`SpriteRenderData.h`、`CommonPasses.cpp`、`CommandBuffer.h`、`FrameAllocator.h`、`RenderGraph.h`、现有材质/Shader。基线 SpriteRenderPass 可参考 render snapshot 持有与图资源声明，不能直接把 VFX 逻辑塞入 SpriteBatcher。

## 1. ECS / Runtime ownership

建议新增反射组件 `VfxComponent`，只保存 authorable 配置：资产 GUID/AssetRef、play_on_awake、seed override、playback_speed、auto_destroy、enabled/visibility、必要公开参数预留（M5 才实现公开参数）。不将粒子数组、运行时状态、GPU 对象加入序列化或组件复制。

`ECS::VfxSystem` 管理 scene-owned `VfxInstance`，以完整 Entity（index + generation）或场景稳定身份识别；不要跨 scene 以裸 entity index 作为键。组件删除、禁用、实体销毁、场景切换、PIE stop、asset unload/reload 时显式处理实例。依据实际 `Register` 的生命周期回调/实体视图机制收敛；若无合适回调，用每帧 reconciliation 清理无效实例，不为此全局重构 ECS。

- 注册到合适的 post-transform/post-animation 阶段（推荐 `kPostAnimation`），使用最新逻辑 transform；在系统执行/同步结束后才形成渲染可读状态。核对 Scene::LateUpdate 是否在 editor edit mode 和 PIE 均调用、是否重复执行，以及动画/骨骼附着 transform 的可用时刻。不要每次 render/capture 调用 Update。
- Play 状态由 game time 驱动，Pause/Stop 不自动重启；edit mode 中默认不推进普通 scene 中的 effect，显式预览/播放可以推进。Play on Awake 每次进入新的运行 scene 实例只触发一次；clone/PIE 不复制 runtime particle state。preview 以后复用同一 simulator/time controller。
- 初期 `VfxSystem` 不为未来 GPU 建虚拟工厂。让 Step 按实例调用、渲染提取独立，禁止渲染器直接执行 CPU Step 或修改运行时。未来 GPU requests 可由 Scene tick 产生、在遍历 View 前统一消费。
- 资产变更：取 `AssetHandle` 的新 snapshot；在安全的 scene 边界重新初始化受影响实例（初期接受视觉重启，明确保留 seed、是否 Playing/Pause 等策略）；运行中 scene 可按策略固定已发布版本，preview 即时更新；绝不能在 read/submit 阶段修改被渲染线程借用的旧资产。删除/缺失资源返回诊断，实例停止/跳过而非悬挂引用。
- Stop/Finished 不在遍历容器时直接删除实体。AutoDestroy 应定义为销毁拥有该特效组件的专用实体（默认 false、明确警告；不得默认销毁挂载特效的角色），通过 Scene 原有 deferred destroy 流程；一次性 effect drain 完成后仅触发一次。M5 脚本使用同一播放语义。

## 2. Playback API（C++ / Agent）

```cpp
// 示意接口：实际签名适配现有 Scene/ECS；不能跨场景隐式解析实体。
void Play(ECS::Entity entity);
void Pause(ECS::Entity entity);
void Resume(ECS::Entity entity);
void Restart(ECS::Entity entity);
void Stop(ECS::Entity entity, EVfxStopMode mode);
void SetPlaybackSpeed(ECS::Entity entity, f32 speed);
```

- StopMode = stop_emitting/stop_and_clear；Play 对 Playing 幂等；从 Stopped/Finished 开始新播放；Paused 用 Resume 恢复，Restart 总是重置时间/seed。失败如 stale entity/missing asset 返回可识别错误；速度非负，0 等价冻结时间但不改变显式状态。
- `scene.add_component`、`scene.set_property`（使用仓库实际等价方法）应能通过 GUID 添加和配置组件；`vfx.control` 新增领域操作，目标 scene_guid + entity_guid（或现有稳定目标协议），action=play/pause/resume/restart/stop/stop_clear/set_speed；不得绕过 run mode、权限和 Scene 的主线程调度。读操作 `vfx.inspect_runtime` 返回实例状态、时间、tick、asset guid/revision、每 emitter 统计（M3 扩展采样）。不需要为每个动词单独注册工具。
- 状态变更是运行时控制，不应自动污染资产 revision；对组件配置编辑使用现有命令/撤销；明确区分 persistent authoring 与 ephemeral playback。

## 3. Render data boundary

渲染层只消费独立 packet，不持有 CPU 模拟数组指针。以下是契约示意，避免为未来 GPU 提前创建无用字段。

```cpp
struct VfxRenderParticle
{
    Vector3f _position;
    f32 _rotation;
    Vector3f _velocity;
    f32 _normalized_age;
    Vector2f _size;
    Vector4f _color;
    u32 _stable_id; // 用于排序 tie-break / debug；实际位宽由 spawn serial 约束
};

struct VfxCpuRenderPacket
{
    // 已完成模拟时刻、Emitter identity、bounds、空间变换、renderer desc/material snapshot；
    // owned immutable render-particle slice；真实 storage 由既有帧槽位/代理机制管理。
};
```

建议 scene tick 结束后提取 snapshot 或利用既有 scene borrow / render proxy 生命周期；每个 View 只读同一模拟结果，创建自己的排序索引和必要 upload。不要复制一整份模拟状态到每个 View。Frame/Scratch Allocator 的 reset 时刻必须匹配使用者；跨渲染线程或延迟 Graph 执行的内存/引用由帧资源所有者保活，不能使用提前 reset 的 scratch 指针。资产/material/texture/mesh 使用对应 Ref/handle snapshot；Renderer 不解析编辑数据或回调 Editor。

未来 GPU packet 是另一个 renderer consumption 路径（particle buffer + visible/alive indices + draw args 等）；当前 render feature 不能把“CPU vector 必须存在”设为所有后端的公开约束。此阶段只实现 CPU packet，不新增空的 GPU 资源字段。

## 4. 绘制实现

### 4.1 Billboard / Stretched Billboard

复用现有 Material、Shader、GPUBuffer 上传和 CommandBuffer；优先 `DrawProcedural(material, pass, 6, instance_count)`，在 VS 由 SV_VertexID 生成 quad，SV_InstanceID 读取紧凑实例数据；若实际现有 instanced draw 更直接则使用 unit quad。以相机 right/up 和粒子位置构造顶点：

```hlsl
float2 local_pos = quad_uv - 0.5;
local_pos *= particle_size;
float2 rotated_pos = Rotate2D(local_pos, rotation);
float3 world_pos = center + camera_right * rotated_pos.x + camera_up * rotated_pos.y;
```

- Stretched Billboard：将速度投影到相机平面并规范化为长轴，长度 = base_length + max(0, speed * stretch)，设上限；零速度、平行视线时回落到普通 billboard，避免 normalize(0)。正交相机同样支持。position/velocity/size 的空间转换统一放在 extract/render 约定处，测试 local rotation/scale，不重复变换。
- instance buffer 采用已有 frame-safe upload 路径。核对当前 SetData→Draw 的提交时机，不能多个 emitter/view 更新同一资源后所有 draw 都读到最后一批；优先合并一次 upload + batch offset，或使用当前引擎支持的独立帧槽/offset。不要擅自新建 ring allocator。
- 默认 white/soft texture 或明确的内建材质保证无素材也能绘制；引用合法 custom material/texture GUID。PSO/Shader 未就绪时不误报成功、记录 pending/error。每个 renderer 的 per-draw 参数不修改被多个 emitter 共享的 Material 资产。
- 输出模式和粒子 shader attribute contract 文档化（UV、color、normalized_age、velocity 等）。使用现有材质着色编程能力，不开放 arbitrary simulation shader。

### 4.2 RenderGraph / Pass placement

新增 `VfxRenderFeature` 和小型 `VfxRenderPass`，在 Renderer 现有注册处接入。依据现有 view config 判断是否绘制，明确 Scene/Game/Preview/Capture 支持；不要把后端逻辑泄漏至 RHI。独立透明 pass 建议排序值 485（实际确认没有冲突后命名常量），晚于透明 mesh 475、早于 CopyColor 500，并检查其他配置下顺序（已有 RTXDI 495 等）。不修改全局 RenderPath 仅为粒子适配。

- 按当前 RenderGraph builder API 声明读取/写入 color、depth read-only、scene depth copy SRV（soft particle）、pre-exposure（若使用）、实际 instance buffer 的访问；color pass 必须 Load 已有颜色而非清屏，输出更新 `_rg_handles._color_target` 的版本。按实际 API 确认 buffer import、资源 state、生命周期；不要手动绕开 Graph barrier，也不要把跨帧资源当 transient。
- depth test 按项目 reverse-Z 约定、depth write off；读取不透明深度副本避免同时将同一资源作为 DSV 与 SRV 发生冲突。无 depth copy 时 Soft Particle 标 unavailable 或禁用并返回明确诊断，不能访问无效 handle。
- Alpha/Premultiplied Alpha 默认按 View depth 后到前排序（不是简单使用世界距离），稳定 tie-break；Additive 可不排序。初期按 emitter/material batch 局部排序，并按 emitter 代表深度排序，明确粒子与 mesh/不同 emitter 交错时不保证全局正确。不要为全局排序大规模改透明管线。对同一 effect 多 renderer 明确各自排序策略。
- HDR linear color 遵循引擎 pre-exposure 约定；正确实现 additive、straight alpha、premultiplied 的 blend/PS 输出；不可在 shader 内对 HDR RGB saturate。SoftParticle：`fade=saturate((scene_linear_depth-particle_linear_depth)/fade_distance)`，两者同一 eye-space 正深度，距离>0；与 texture alpha、over-life alpha、premultiplied RGB 正确组合。
- Flipbook：rows/cols 正整数，frame index clamp，支持 normalized_age 或 fps/loop 模式（明确 UV 原点和 row 顺序）；初期不需要帧间插值，Atlas 边缘采样需防串色。renderer 输出 size/color/age 与 M1 语义一致。
- TAA/体积雾/曝光：复用现有约定，测试启停 TAA、Bloom、反向 Z、预曝光。初期可采用现有 Sprite 的 pre-TAA policy，不声称已处理粒子 motion vector/reactive mask；记录拖影限制，不能为视觉验收禁用全引擎 TAA。

### 4.3 Bounds / Budget

保守 bounds 包含全部可见粒子位置、最大 size/stretch，不能只用 emitter transform；无粒子不提交 draw。每 View cull，默认 offscreen 继续模拟（保持生命周期和再次可见的连续性）；初期不做不可见停止模拟或 LOD。设 scene/global 粒子容量预算、明确拒绝/降级策略，记录 dropped/reason；避免因大量 effect instance 无上限 reserve。按需统计 CPU payload 与 GPU instance upload bytes，使用现有 allocator/tag 设施，不重复统计 committed allocation 和 payload。

## Validation / Acceptance Criteria

- [x] 创建场景资产，添加 VfxComponent，Play on Awake、Pause/Resume、StopEmitting、StopClear、Restart、速度、AutoDestroy 均正确；保存/加载与 PIE clone 后状态隔离，禁用/删除/卸载无 crash/悬挂引用。
- [x] 场景 A：喷泉（gravity、alpha/additive）、爆炸（Burst + fade）、持续火焰（rate/loop）；验证 CPU 模拟 tick/粒子数与 M1 一致。SceneView+GameView 同时打开、加第三相机/捕获时，给定 N scene steps 后 tick 增量仍为 N；0 View 时生命周期照常完成。
- [x] Billboard 朝向、正交/透视、零速度拉伸、local/world 移动、旋转/缩放、HDR Bloom、三种 blend、Flipbook、SoftParticle 与深度交界；保存截图与 render pass capture（现有工具）。至少两种深度相交案例验证 reverse-Z。
- [x] 同帧两个 emitter 使用不同材质/数据、两相机同时渲染，确保 upload/参数没有最后一次覆盖；粒子数为 0 时不 draw；离屏 cull 不影响 simulation。
- [x] DX12 debug layer 与实际 renderer 无新增 resource state/lifetime 错误；反复创建/销毁特效与切换场景，内存回落到稳定区间（区分 allocator retained capacity，不凭工作集判泄漏）。记录 baseline/after 数据。
- [x] `vfx.control`/`vfx.inspect_runtime` 经真实 Automation 调用，权限/无效目标/状态转换有测试。GPU simulation 仍不可用；检查 VfxRenderFeature 不依赖每粒子 CPU 模拟内部结构。

## Outcomes / Next Step / Resume

记录三种测试场景资产、截图、日志、CPU/GPU 绘制统计、多 View tick 证据、透明排序/TAA 限制，更新 progress.md；本轮通过后在M2停止；后续明确请求M3时再进入，不使用用户当前scene冒充独立预览。


M2 automated acceptance PASS (2026-12-03): build-17, runtime-10 all8 tests, native-editor-run-03 real dual-view pixels/RPC/tick and exact GPU recovery. See m2-validation-report.md. Stop at M2; M3 has not started.
