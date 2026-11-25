# M2 — RenderPath 与 RenderFeature/Pass 契约重构

## Purpose

解决 `Renderer::CollectViewPasses()` 把基础管线选择、Debug 模式、Probe 条件和 Feature 调度混合在一个巨型分支中的问题；让新增 Forward/PathTracing/Probe 模式不继续扩展 Renderer 的硬编码 switch。

## Scope

- 定义 `RenderPath` 与 `RenderViewCapabilities`（可先集中在 `Renderer.h` 或单个 `RenderPath.h`）。
- 让基础 Scene Pass 由 `BuildBasePasses(...)` 分别组织；将 Debug/Wireframe 作为输出/叠加选项处理。
- 重构 `RenderFeature::SupportsView(...)` 与 `AddRenderPasses(...)`；移除 Renderer 内 `EFeatureViewPolicy` 表与重复判断。
- 规范 `RenderPassEvent` 仅决定构建注入阶段；确保 Graph 依赖完整，补充 Side Effect/Ordering 测试。
- 统一 Built-in、Editor、自定义 Feature 的注册和所有权；不保留原签名重载。

## Non-goals

- 不在 M2 重写 RenderGraph 的 DAG 算法；仅新增/修正已有公开依赖表达能力。
- 不实现真正的 Forward+/移动渲染；只确认可以无侵入增加新 path。
- 不引入完整 Feature Graph、配置脚本、运行时反射驱动的排序系统。
- 不在 M2 全量拆解 `RenderingData`，这是 M3 的大切换点。

## Architecture Constraints

- **基础 RenderPath 负责基础 Geometry/Lighting/Shadow/Sky/Transparency Pass；Feature 负责可选效果**。ShadowSystem、EnvironmentSystem 保持独立服务，而非成为“万能 Feature”。
- 内建 Feature 和 Editor Feature 通过统一 Descriptor/`SupportsView` 接入；禁止 Renderer 对 `SSAO/VolumetricFog/DDGI/RTXDI` 等名字建立逐项特判。
- `ERenderPath::kPathTracing` 是从请求、设备能力和 PathTracing Feature 状态解析出的**单次 View 决议**；不能在收集后再修改导致 Pass 与 UI 状态不一致。
- 不用继承层级强制所有路径共用大量空虚函数。轻量函数 `BuildDeferredPasses / BuildPathTracingPasses` 足够，确有复用收益再拆类。
- `SupportsView` 必须是无副作用查询；不能进行 GPU allocation、重置历史纹理或偷改 Renderer。
- Feature 指定注入时机仅影响 Pass**记录次序**；执行依赖必须由 Graph Resource Read/Write 或明确的控制依赖表示。两个独立无依赖 Pass 允许重排。

## Baseline

- `Renderer.cpp` 第 476–566 行附近：`CollectViewPasses` 通过 `is_probe/raytracing/_mode` 构造 Pass，再按 `_features` policy switch 添加 Feature。
- `Renderer.h` 包含 `EFeatureViewPolicy`、`RenderFeatureEntry::_policy`、多组具体 Pass 成员。
- `Features/RenderFeature.h`：`AddRenderPasses(Renderer&, const RenderingData&)`，`ERenderPassEvent`。
- `Editor/Src/Render/PickPass.cpp`、`EditorDebugFeature.cpp` 和 `Engine/Src/Render/2D/SpriteRenderFeature.cpp` 依赖旧注入接口。
- `RenderGraph.cpp` 基于资源版本构造依赖，不承诺无依赖节点按 Event 顺序执行。

## Target Outcome

RenderPath 作为可读可测的基础 Pass 构建策略；Renderer 只解析一次 ViewPath 并遍历 Feature。Feature 能自行说明 Camera/Probe/PathTracing/Projection 类型条件，Editor 特性不用把策略登记在 Renderer 的内部表。

## Relevant Files

- `Engine/Inc/Render/Renderer.h`, `Engine/Src/Render/Renderer.cpp`
- `Engine/Inc/Render/Features/RenderFeature.h`
- `Engine/Inc/Render/Features/CommonPasses.h`, `Engine/Src/Render/Features/*.cpp`, `Engine/Src/Render/2D/SpriteRenderFeature.cpp`
- `Editor/Src/Render/PickPass.cpp`, `Editor/Src/Render/EditorDebugFeature.cpp`
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`, `Engine/Inc/Render/RenderGraph/RenderGraph.h`
- `Editor/Src/Widgets/EditorLayer.cpp`, `Editor/Src/Automation/AutomationCaptureService.cpp`

## Milestones

M2 是独立验收的重构阶段。内部实施顺序：

1. **确定渲染路径决议**：增加 `ERenderPath { kDeferred, kPathTracing, kForward }`，以 `ViewKind / Request / Camera / DeviceCapabilities / FeatureActive` 解析路径。Forward 枚举可保留，但不能误报 Forward 功能已完成；没有实现时拒绝/明确退回已支持路径并测试。
2. **建立明确的单视图状态**：用轻量 `ResolvedRenderViewConfig` 固定 `_path`、`_is_probe`、`_is_perspective`、`_enable_shadow`、`_enable_postprocess`、`_render_sky`、`_debug_shading` 等；其值为本次 View 的快照。不要让收集时再次从 Renderer 的当前 `_render_request` 读取不一致值。
3. **拆分基础编排函数**：把 `CollectViewPasses()` 分解为 `BuildDeferredPasses()`、`BuildPathTracingPasses()`、`BuildProbePasses()`（如 Probe 有特殊资源需求，优先通过 ViewPurpose 参数化 Deferred，而非永久第三套复制逻辑）及 `BuildOverlayPasses()`。按现有基础功能逐一迁移，GPU pass 本体尽量不改。
4. **替换 Feature 接口**：参考下方示例定义 `SupportsView` / `AddRenderPasses`，并迁移所有 Built-in/Editor/External Feature。Feature 注册表保留**明确 owner**（内建由 Renderer 持有，编辑器借用且必须在 Renderer 销毁前 Detach），不保留 `_policy`。
5. **统一状态查询**：将 `IsFeatureRequested()` 的含糊语义区分成“用户/编辑器请求启用”和“该 View 实际已调度”，避免 Automation 测试 UI 提示 enabled 但当前 View 不支持。UI 状态读取与 Renderer 解析使用同一规则。
6. **Pass 依赖验证**：验证 `kAfterGbuffer`、`kBeforePostprocess`、Gizmo/Debug、DDGI、TAA、Bloom 依赖图。业务效果必须显式 `Read/Write`；如有真正无资源的 GPU 副作用，使用 Graph 显式顺序机制（若现有 Builder 不支持，增加最小 `DependsOn`，不扩展为通用 TaskGraph）。
7. **清理特殊逻辑**：删除旧 Policy 分发和名词混用；渲染模式配置只在 `ResolveViewConfig()` 一处生效。

### 参考接口（表达目标，不是强制逐字实现）

```cpp
struct ResolvedRenderViewConfig
{
    ERenderPath _path = ERenderPath::kDeferred;
    ERenderPurpose _purpose = ERenderPurpose::kCamera;
    bool _is_perspective = true;
    bool _enable_postprocess = true;
    bool _enable_shadows = true;
};

class RenderFeature
{
public:
    virtual bool SupportsView(const ResolvedRenderViewConfig &view_config) const = 0;
    virtual void AddRenderPasses(RenderPassCollector &collector, const ResolvedRenderViewConfig &view_config) = 0;
};
```

`RenderPassCollector` 如果只包装现有 `Renderer::EnqueuePass()` 而没有额外验证价值，可直接用简单的 `Vector<RenderPass*> &` / Add 方法；**禁止为一个容器转发建复杂类**。M3 会进一步替换参数为真正 ViewContext，M2 不为此提供双接口适配器。

## Current Milestone

**M2 Accepted（2026-11-24）。** M1 剩余图像门经用户明确授权 USER_RELEASED，未验收项仍保留；M3 尚未开始。

## Progress

- [x] 单点 RenderPath 解析：Deferred / PathTracing 单次决议；不可用或未请求时退回 Deferred；Forward 未实现，不被选择。
- [x] 基础 Pass 构建与可选 Feature 分离，拆分 Deferred、PathTracing、Probe、Overlay 构建入口。
- [x] 全部内建、Editor 和验收 Feature 迁移至 `SupportsView` 与带 `ResolvedRenderViewConfig` 的注入接口；移除 `EFeatureViewPolicy`。
- [x] Feature requested/scheduled 状态在 Renderer、Editor UI 和 Automation 中区分一致。
- [x] Graph producer/consumer resource ordering smoke 通过；Feature policy Graph 快照覆盖 PathTracing 与 Deferred 调度。
- [x] Debug 构建、路径解析 smoke、GPU feature policy smoke 和后台 Editor Deferred/PathTracing 图像抓帧通过。

## Decision Log

- 功能区分优先基于 Path/Capability/Purpose，不扩大通用的 `kAnyView/kRaster/...` 枚举。
- `SupportsView` 是 pure query，不触发初始化，避免多个 View 顺序变化带来状态污染。
- 允许把 Probe 作为 ViewPurpose 驱动 Deferred 的配置变体，而非永久制造完整 Probe Renderer。

## Surprises & Discoveries

- 当前 PathTracing 通过 `_raytrace_gi->PrepareForView()` 参与是否进入路径的判断，`PrepareForView()` 的副作用和失败恢复必须单独梳理，确保路径决议是有意的一次性 Prepare，不要混在 Feature 的无副作用 SupportsView 中。
- 当前 UI/Automation 读取 `IsFeatureRequested()`，而“requested”和“scheduled”不等同；检查 Editor 的开关显示及工具侧依赖。

## Validation

| 检查 | 结果 | 证据 |
|---|---|---|
| Debug 编译 | PASS | 2026-11-24 再次执行 `cmake --build --preset build-debug`，Engine、Editor、RenderPathContractSmoke 等目标成功；随后 `--target TaaGpuAcceptance` 成功 |
| RenderPath 纯逻辑 | PASS | `RenderPathContractSmoke`，6 cases |
| Feature/View GPU 策略 | PASS | 重建后 `TaaGpuAcceptance.exe <project> <output> <EngineConfig.json> --feature-policy`，退出码 0、D3D12 errors=0；覆盖 Deferred、PathTracing 请求/回退、Probe、正交 Fog 过滤、显式 Feature override 和 Graph 快照。新日志位于 `F:\AiluEngine\TestArtifacts\RenderArchitecture_M2_20261124\taa_feature_policy_recheck` |
| Graph 资源排序 | PASS | `RhiValidation --case RG-CONTRACT`，退出码 0、errors=0；producer→consumer resource ordering edge 断言通过 |
| Editor Deferred 图像 | PASS | 后台 Editor；`DeferredLightingPass`、`ToneMapping`、`FinalBlit` 与 MainWindowUI 抓帧，场景 `02_RedFloor_WhiteWall` |
| Editor PathTracing 图像 | PASS | 后台 Editor 切换 PathTracing 后 `ToneMapping`、`FinalBlit` 与窗口抓帧；设置已恢复为 Deferred |
| RayTrace GI 中间 Pass 专项抓帧 | PARTIAL | Editor capture selector 未命中该中间 Pass；路径最终图像及 TAA feature-policy Graph snapshot 验证通过 |
| 遗留策略搜索 | PASS | 已删除 Renderer 的 `EFeatureViewPolicy` 调度表；各 Feature 通过 `SupportsView` 声明能力 |

图像与运行证据仅来自后台 Editor 与 `ailu-render-frame-validation`。输出位于 `F:\AiluEngine\TestArtifacts\RenderArchitecture_M2_20261124`。设备不支持硬件 RT，PathTracing 验收使用当前 compute path；这不影响所测 RenderPath 调度契约。

## Known Follow-ups

M3 将 `RenderingData` 切换为 Scene/View/Graph 上下文；不要为 M2 产生第二套长期入参。

## Outcomes

**Accepted。** 新增 `Test/RenderPathContractSmoke.cpp`；修改 Renderer/RenderingData/RenderFeature 与全部内建、Editor、验收 Feature 调度调用方，以及 `Test/RhiRenderGraphValidation.h` 的资源依赖断言。没有进入 M3。完整证据清单、输出目录和已知限制见 `progress.md`。工作树保持未提交。

## Resume Protocol

本阶段已验收。后续恢复工作按 `README.md → progress.md → m3-scene-view-contexts.md`；只有用户明确要求继续后才开始 M3。
