# M3 — Scene/View/Graph 数据作用域与资源生命周期重构

## Purpose

将“一个 `Renderer::_rendering_data` 持续被所有 Camera/Probe/Feature 重写”的模式改为**Scene 每帧共享、View 每次独立、Graph 仅在当前构图期存在**。这是本次重构工作量最大、也是最重要的 Milestone。

## Scope

- 建立明确的 `RenderFrameContext / SceneRenderData / RenderViewContext / RenderGraphResources` 数据边界（命名可调整，但作用域必须保持）。
- 让 `SceneRenderPreparation` 只构造 request-independent 的 Scene 数据；拆解旧 `RenderingData` 并一次性迁移所有 Pass/Feature/Graph callbacks。
- 独立管理每个 View 的 Camera 常量、分辨率、Cull、Shadow、曝光、后处理、Graph Handle、输出和历史资源。
- 删除 Renderer 的 `_active_cam/_active_view_data/_render_request/_rendering_data/_active_camera_hash` 这类依赖当前隐式状态的成员，或将其变为只在 `RenderView` 栈帧可访问的局部状态。
- 解决 Request 配置污染 Scene 常量缓冲、View/Shadow 数据悬挂指针、Scene Prepare 对单 Camera 的偶然依赖。
- 使预先并行 Culling 的数据可按 SceneFrame 和 ViewID 找到，且不会因 Camera 遍历次序而失效。

## Non-goals

- 不把所有 Camera 合并到一个 Graph；不引入分布式任务调度框架。
- 不在 M3 重写 `ScenePrimitive` 的 GPU layout、Material/Light 算法和大部分 HLSL；**仅因修复 per-view flags 所需的 ShaderInterop + shader 修改属于范围内**。
- 不承诺真正的并行 GPU CommandBuffer 录制；先确保所有可能被异步访问的数据有清楚生命周期。

## Architecture Constraints

### 期望数据拥有关系

```text
RenderPipeline（唯一 Frame owner）
  ├─ FrameResource / frame slot / frame index
  └─ SceneFrameContext
      ├─ SceneRenderData（仅本帧，按 Scene ID/Revision 索引）
      │   ├─ Primitive snapshot / MaterialData / Scene Lights
      │   └─ Shared scene GPU buffers（frame slot 内保持有效）
      └─ RenderViewRequest[]
              ↓
       Renderer::RenderView(...)
         ├─ RenderViewContext（该 View 独立，含 Request/Cull/Shadow/ViewCB）
         ├─ RenderGraphResources（该次 Graph 独立，全部 RGHandle）
         └─ RenderGraph::Execute(RenderPassContext)
```

- `RenderFrameContext`：帧编号、FrameResource/slot、只读渲染设置快照；不得带可变 CurrentCamera。
- `SceneRenderData`：不可变/稳定引用的 Primitive/Material/Light 与基础 GPU Buffer；`PrepareSceneFrame` 对同一 Frame + Scene 只构建一次。支持多个 Scene 时按 SceneIdentity 区分，不可用简单 `_is_prepared` 布尔忽略 Scene 变化。
- `RenderViewContext`：目标 Camera 快照/ViewId/ViewPurpose、`RenderRequest`、CullResult、ViewCB、ShadowSet/ShadowBuffers、OutputSize、PostprocessSettings、Environment per-view policy；所有值初始化且生存期覆盖 Graph Record+Execute。
- `RenderGraphResources`：当前 Graph 的 GBuffer、Color、Depth、Motion、HZB、Exposure、DDGI/Volumetric 等 `RGHandle`；Graph 结束即失效；不得复制给下一 View。
- Temporal History：按稳定 `ViewId`（不是临时 Camera 指针）由明确 Owner（TAA/Exposure/upscaler 等）管理，重建依据尺寸/格式/模式变更；Editor Preview 与普通 Camera 不可误共享。
- 只读对象的 `const` 与指针生存期应可推导。`SceneRenderData` 的引用不应逃逸 Frame；`ShadowSet` 不应指向被 `Render()` 局部变量销毁的地址。

### 建议接口（简化示例，可按项目类型系统调整）

```cpp
struct RenderFrameContext
{
    u64 _frame_index = 0u;
    FrameResource *_frame_resource = nullptr;
};

struct RenderViewContext
{
    u64 _view_id = 0u;
    const SceneRenderData *_scene_data = nullptr;
    const Camera *_camera = nullptr;                 // 仅在稳定生命周期受约束的同步 RenderView 中使用
    RenderRequest _request{};
    CullResult _cull_result{};
    ShadowSet *_shadow_set = nullptr;               // 只借用 RenderView 生命周期内的对象，不缓存
    u32 _width = 0u;
    u32 _height = 0u;
};

struct RenderPassContext
{
    const RenderFrameContext *_frame = nullptr;
    const SceneRenderData *_scene = nullptr;
    const RenderViewContext *_view = nullptr;
    RenderGraphResources *_resources = nullptr;     // 仅 Graph Record 阶段可变
};
```

注意：上面只是表达数据归属，不要求真的把可移动大容器放在这些小结构体里。`Camera*` 不可用于异步/排队 ViewRequest；M4 将引入值快照或明确所有权。

## Baseline

- `Engine/Inc/Render/RenderingData.h` 的 `RenderingData` 同时拥有场景缓冲指针、Camera/Shadow/Cull、纹理 Handle、Postprocess/GI、尺寸、Graph handles。
- `SceneRenderPreparation::Prepare()` 目前传入并修改 `RenderingData&`，其中 `PrepareScene()` 在 per-scene CB 写 `g_EnvironmentEnabled` 并受 `request._feature_flags` 影响。
- `Engine/Inc/Render/ShaderInterop.h` 声明 `CBufferPerSceneData::g_EnvironmentEnabled`；`Engine/Res/Shaders/hlsl/lighting.hlsli` 读取该字段。
- `Renderer.cpp` 的 `PrepareViewSettings()`、`PrepareCamera()`、`PrepareViewTargets()` 和 `EndScene()` 使用不同粒度的成员和 `RenderingData::Reset()` 进行部分覆盖。
- `SceneRenderPreparation::IsPrepared()` 只判断 `_scene_render_data._scene != nullptr`，不是多 Scene/Request 的严格 Cache Key。
- `RenderGraph::Execute(GraphicsContext&, const RenderingData&)` 与 RenderPass 的 `OnRecordRenderGraph(..., RenderingData&)` 把旧大结构体直接暴露给 Graph 与所有 Pass。

## Target Outcome

- 不存在活跃的 `struct RenderingData` 万能运行上下文（如需要仅保留被明确重命名的**专用数据类型**）。
- Scene GPU CB/Buffer 不依赖当前 View 的 FeatureFlags；两个相机、Probe 与主相机任意顺序渲染结果一致。
- 每个 View 构图前得到全新 `RenderGraphResources`；无跨 View 复用 RGHandle 或用上一 Camera 的分辨率判断当前 View 历史。
- RenderGraph 回调参数传入稳定 PassContext；View/Scene 常量绑定不污染后一个 View 的记录过程。

## Relevant Files

- `Engine/Inc/Render/RenderingData.h`（拆解重点），可能新增 `Engine/Inc/Render/RenderViewContext.h`
- `Engine/Src/Render/SceneRenderPreparation.h/.cpp`、`Engine/Src/Render/Renderer.cpp/.h`
- `Engine/Inc/Render/Features/RenderFeature.h`、`Engine/Src/Render/Features/*.cpp`、`Engine/Src/Render/2D/*`
- `Engine/Inc/Render/RenderGraph/RenderGraph.h`、`Engine/Src/Render/RenderGraph/RenderGraph.cpp`
- `Engine/Inc/Render/ShaderInterop.h`、`Engine/Res/Shaders/hlsl/lighting.hlsli`及所有 `g_EnvironmentEnabled` 引用
- `Engine/Inc/Render/FrameResource.h`、`Engine/Src/Render/FrameResource.cpp`、`Engine/Src/Render/Camera.cpp`
- `Editor/Src/Render/PickPass.cpp`、`Editor/Src/Render/EditorDebugFeature.cpp`、Automation/Debugger/TexturePreview 调用点

## Milestones

### 实施顺序

1. **建立字段用途清单（必须先做）**：对 `RenderingData` 全字段按 `Frame/Scene/View/Graph/History/Debug` 归类，逐个标注写入者、读取 Pass、生命周期、是否跨 View、是否可变；把清单附到当前实现 PR/commit 或 `progress.md`，防止漏迁。不要仅按字段名猜作用域。
2. **SceneFrame 准备**：`SceneRenderPreparation::Prepare` 改为只写 `SceneRenderData` 和 FrameResource；Material、Primitive、SceneLight、Environment 基础数据只上传一次。Scene identity/scene revision/frame slot 作为缓存基础；支持 Editor Scene 切换和同帧 Probe/Camera 复用。外部 SceneRenderer 不得更改该结果。
3. **解决 Scene Request 混写**：保留 Scene 层 `g_EnvironmentIntensity` 等场景固有参数，将 `request._feature_flags` 的启用位迁移到 `CBufferPerCameraData`（或独立 ViewCB）的已定义 `_RenderFeatureFlags`，修订 `lighting.hlsli` 中 `g_EnvironmentEnabled` 使用逻辑。若要删除原 per-scene 字段，更新 ShaderInterop/HLSL 编译及相关依赖，不保留两个权威字段。
4. **引入 ViewContext**：为每个 View 配置唯一 ViewID（含 CubemapFace/Preview Purpose/Probe 实例区别）；准备 View 常量、Culling、ShadowSet、光源 Shadow 绑定、Postprocess、尺寸、输出目标，数据存放在该 View 的生命周期内。由 Camera/Request 生成明确快照，不能从 Renderer 上一次 Render 调用读取 `_render_request`。
5. **GraphResources 剥离**：把 `_rg_handles` 与所有旧 `RTHandle` 的混合用途分开。Scene 内 Graph Import 每 View 显式执行；新增 `RenderGraphResources` 只记录本 View 的 transient/import handles，并在执行/销毁阶段统一失效。
6. **修改 Graph/Pass 签名**：一次性迁移所有 `OnRecordRenderGraph`、`RenderFeature::AddRenderPasses`、RenderGraph Executor lambda、RenderGraph Debugger、Editor Feature、Capture Pass。**禁止在这个阶段留旧版 `RenderingData&` overload。** 在 GPU 回调中使用只读 Frame/Scene/View 信息，Handle 变化只发生在 Setup/Record 阶段。
7. **消除 Global Current State**：把 `_active_cam/_active_view_data/_rendering_data/_render_request/_active_camera_hash` 与隐式 `_target_tex` 在 Renderer 核心渲染路径中的依赖替换为显式参数或局部状态；GraphicsContext/Shader 全局绑定如暂不能消除，必须为单 View 顺序录制、绑定前后时机写清楚，并测试连续 View 不互相污染。
8. **资源与历史**：建立 ViewStateCache 的有效性判断（StableViewId + target size + format + mode），处理 Camera 销毁/Scene unload/窗口 resize 后的安全淘汰；避免因尺寸组合增加的缓存无限增长。历史纹理跨帧使用 Ref/Owner 管理，不跨帧存 RGHandle。
9. **完整 Pass 回归**：分组检查 Deferred/GBuffer、Shadow、TAA/Motion、PostProcess、Fog、DDGI/Surfel、RayTracing/RTXDI、Sprite、Editor Picking，确认所有人读取正确的新 Context。

### 关键边界检查

| 数据/资源 | 不允许 | 期望 |
|---|---|---|
| `SceneRenderData` | 第一个 Probe Request 改写共享环境开关 | 场景固有常量稳定，FeatureFlags 由 ViewCB 控制 |
| `CullResult` | 下一个 View 改写前一个 View 数据 | 按 View 独立生成/存放 |
| `ShadowSet` | Renderer 保存地址指向上一层栈变量 | View 期内明确 Owner/引用 |
| `RDG::RGHandle` | 传给下一 View 或下一帧 | 每 Graph 重建并匹配 Import |
| Temporal History | 基于 Camera 临时指针复用 | 稳定 ViewID + 适用性/尺寸/格式验证 |
| GPU Global Binding | Feature 在异步执行时偷偷覆盖全局状态 | View/Pass 明确 Bind，只读录制参数 |
| FrameResource | 尚未 GPU 完成就回收 | 使用既有 FrameSlot/Fence 管控 GPU 生命周期 |

## Current Milestone

仅 M2 Accepted 后启动。第一步必须先做字段用途清单，不得直接机械搜索替换。

## Progress

- [ ] 旧 `RenderingData` 字段和调用图清单
- [ ] SceneFrame/SceneRenderData 只含 Scene 数据
- [ ] ViewContext/ViewState/GraphResources 拥有关系明确
- [ ] per-view FeatureFlags → ShaderInterop/HLSL 同步
- [ ] 所有 Pass/Feature/Graph/Editor 参数一次性切换
- [ ] 多 Camera/Probe/Scene/Resize 回归与资源生命周期检查

## Decision Log

- `g_EnvironmentEnabled` 的请求相关开关必须迁移为 View 语义，不允许继续由首次 PrepareScene 决定。
- Graph Handle 只在本 Graph 有效；历史只能存实际纹理与有效性元数据。
- M3 可以跨多个 subsystem 改动和编译失败中间态，但**阶段完成时必须整体编译并验收通过**；内部变更建议按子提交组织，阶段外不可推进。

## Surprises & Discoveries

- Camera 的抖动、Exposure/TAA、GI 或 UpScaler 可能在多处建立历史缓存；所有 Owner 要列清单，并检查是否通过 Camera RuntimeId 混用不同 Purpose。
- `SceneRenderPreparation` 当前使用 Shader/ComputeShader 全局绑定，这种调用可以在**顺序录制**时继续存在，但需将每 View 参数边界固定；未来并行录制时可能必须移出全局注册。
- Editor `Preview` 有独立 dirty/revision 逻辑，不能只用 Camera* 或尺寸作为 ViewID。

## Validation

- [ ] 所有 M1/M2 用例仍通过；编译所有 Engine Features、Editor Picks、Automation、ShaderInterop/HLSL。
- [ ] 相机 A/B 分辨率交替（例如 1280×720/640×480）连续 10 帧，A/B 的历史、Cull、Exposure 不互串。
- [ ] A 与 B 使用相反 LayerMask 与不同 Postprocess，切换渲染次序结果一致。
- [ ] 摄像机与 ReflectionProbe/StaticDiffuseProbe 的提交顺序颠倒时，主相机环境光/IBL FeatureFlags 结果一致。
- [ ] Scene 切换、Editor Preview 激活/关闭、Camera 销毁重建后无旧 View 引用与 GPU 资源使用错误。
- [ ] Graph Debug 各 View 显示其自己的资源名称、尺寸、Pass 和有效相机身份。
- [ ] 逐字段审计确认旧 `RenderingData` 无活跃定义与老接口；临时/历史资源所有权检查通过，Release/Resize 后无缓存无限增长。
- [ ] PIX/RenderDoc 或现有 GPU 验证工具无明显 lifetime/resource state 错误；记录命令与结果。

## Known Follow-ups

M4 处理异步 Capture 请求与 Camera Stack 生命周期，因此 M3 只保证**同步 RenderView** 中的借用引用安全；不允许先实现延迟队列却继续借用 Stack Camera。

## Outcomes

待执行；填写字段迁移清单、测试证据与合入 commit 于 `progress.md`。

## Resume Protocol

仅在 M2 Accepted 后进入本阶段；每次续做先对照字段迁移清单和本文件的“关键边界检查”，修好当前阻塞再继续。
