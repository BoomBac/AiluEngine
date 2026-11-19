# AiluEngine Surfel GI 实现剥离与 Debug 骨架保留 · ExecPlan

> 源码基线：用户上传 `AiluEngine_Source(6).zip`，2026-11-18。本文是**未来让 Agent 实施的计划**，不是已执行结果。目标不是重构或修好旧 Surfel，而是有证据地移除复杂算法，并留下未来可由开发者亲自逐步重建的接入和观测骨架。

## Purpose

现有 Surfel GI 的数值表现不满意，且算法累积了过多复杂、彼此耦合的 AI 实现。核心任务是**算法归零、框架不丢、Debug 先行、渲染结果不回退**。移除之后，代码库中不应藏有继续执行的旧 Surfel 放置、迁移、邻域光照、历史更新或可见性查询算法。

## Scope

1. 留住 `SurfelGIFeature` 在 `Renderer` 中的接入、生命周期、ECS Component、旧场景读写兼容、Inspector 的 Debug 控制能力、RDG Debug Overlay 接口。
2. 把 Debug 设施与原 Surfel 点池生命周期拆开：独立的**小容量 Debug 数据源**（先 CPU fixture、可选显式注入），支持盘片位置/方向/半径、Cascade 着色、伪造光照值/更新年龄、16×16 tile grid、coverage heatmap。
3. 令正常运行时的 Surfel GI 输出始终**无效**，Deferred Lighting 按现有优先级退回 `DDGI -> Static Diffuse Probe -> 原有 IBL/环境策略`；不能把 Debug fixture 当成真实间接光。
4. 在独立 Debug 能运行后，删除旧 GPU 放置、网格、迁移、光照、双反弹、可见性、Gather、CPU 跟踪辅助设施及关联资源。清理 Shader assets、宏/ShaderProperty、冗余工具、已失效的自动化指令。
5. 验证无旧算法执行、无大缓冲分配、无旧 shader 被加载，以及关闭 Debug 时绝不增加 Surfel 专属 GPU 工作。

## Non-goals

- 不在本次重新实现任何真实 Surfel placement、ray tracing、lighting、GI gather、降噪或级联采样。
- 不顺带重构 RHI、RenderGraph、DeferredLighting、DDGI、场景序列化框架。
- 不重新设计完整 GI 架构；保留少量清晰、稳定的空钩子即可。
- 不修改 `DDGI`、静态探针或 IBL 的物理定义，不把 Debug 假数据写入光照路径。
- 不强行删掉旧场景的 Serialized 字段，使旧 `.alasset` 场景无法加载。

## Architecture Constraints

- **先保留 Debug 再删实现**：任何阶段不得出现“Debug 功能待将来恢复”的验收状态。
- 仅 Renderer/Feature 拥有生命周期；DebugPass 只读取 Debug 数据，不借用 `_surfel_state/_draw_args/_surfel_pool` 的旧算法语义。可保留相同 `SurfelData` 绘制顶点 ABI，若如此，必须把调试 ABI 与生产算法的语义分开注释。
- Debug source 的有效性独立于 `SurfelGIComponent::_lighting_enabled` 和旧 RayTracing scene；可在不支持 DXR 的设备上工作。
- **禁止常驻创建旧容量的 GPUBuffer**：Debug fixture 默认上限建议 4,096，初始 0；按需上传，且容量由 Debug 系统管理。不是把 262,144 的池继续分配但不使用。
- RDG 正确声明 Texture/Buffer read-write 和 indirect read；不允许 Shader 读未准备好的 buffer；禁用功能时所有 handle 清零。
- Editor 的 Component 属性/场景数据迁移以兼容为先：保留老字段序列化，旧算法参数在 Inspector 里隐藏或标成 `[Legacy / Inactive]`；不要删除生成的 `*.gen.cpp/*.gen.h` 后不重生。
- 代码风格：变量小写下划线、成员 `_` 前缀、静态变量 `s`、常量 `k` 前缀驼峰，类/函数驼峰；建议单行不超过 160 列。
- Agent 不允许“修顺手”恢复旧 GPU pass；任何超出文件清单的变更记录理由和测试。

## Baseline：基于本次上传源码的准确定位

### 现存 GPU/CPU 数据流

```text
SurfelGIComponent (Scene / Prefab / Inspector)
  -> Renderer::SurfelGIFeature::AddRenderPasses
  -> SurfelPlacementPass
      Frame Prepare / Owner Update / Maintenance / Grid + Query Grid
      Coverage -> Candidate -> Claim -> Commit / Migration / Debug Draw Args
  -> SurfelLightingPass
      RT scene updates / invalidation / schedule / ray updates / optional two-bounce
  -> DeferredLightingPass::RecordGather
      Visibility Bounds -> Visibility Gather -> RGBAHalf irradiance + validity
  -> deferred_lighting.hlsl
      DDGI 优先；否则 Surfel；再否则 Static Diffuse Probe；剩余走环境策略
  -> SurfelDebugPass
      disk / coverage heatmap / tile grid / migration finalize / query stats
```

### 主要文件与处置（**不要按文件名无差别删除**）

| 文件 | 基线角色 | 目标动作 |
|---|---|---|
| `Engine/Inc/Render/Features/SurfelGI.h` | Feature/3 pass、`SurfelData`(96B)、`SurfelLightingData`(80B)、大量 GPU 资源/调度状态 | **保留并瘦身**。Feature + DebugPass + 最小 debug ABI；可留 Placement/Lighting 空壳但不入队 |
| `Engine/Src/Render/Features/SurfelGI.cpp` (2175 行) | 主录制、资源初始化、放置/光照/Debug 全流程 | **重写为短的框架及 Debug 实现**；移除所有旧计算和大容量 buffer |
| `Engine/Res/Shaders/hlsl/Compute/surfel_placement.{hlsl,alasset}` (1720 行 shader) | 所有点生成、迁移、网格等 | 删除（若复用 DrawArgs/Coverage，先迁入**新的 Debug-only shader**） |
| `Engine/Res/Shaders/hlsl/ray_trace/surfel_lighting.{hlsl,alasset}` | 真实光照、调度、双反弹 | 删除 |
| `Engine/Res/Shaders/hlsl/Compute/surfel_gather.{hlsl,alasset}` | 全屏 Irradiance gather | 删除 |
| `Engine/Res/Shaders/hlsl/Compute/surfel_visibility_bounds.{hlsl,alasset}` | 场景 AABB 层级/加速否证 | 删除 |
| `Engine/Res/Shaders/hlsl/surfel_query.hlsli` | 几何权重、可见性、跨层采样、拟合 | 删除 |
| `Engine/Res/Shaders/hlsl/surfel_visibility*.hlsli` | segment test/bounds certificate | 删除（若有其他依赖则先确认，仅与 Surfel 关联） |
| `Engine/Res/Shaders/hlsl/surfel_common.hlsli` | 生产数据、常量、级联函数 | 精简为 Debug 必须的 ABI 或改为 `surfel_debug_common.hlsli` |
| `Engine/Res/Shaders/hlsl/surfel_disk.{hlsl,alasset}` | 16 段 Debug disk + shader | **保留/轻改**，Debug source 解耦 |
| `Engine/Res/Shaders/hlsl/surfel_coverage_debug.{hlsl,alasset}` | coverage 全屏灰度可视化 | **保留**，改由 Debug-only coverage source 填充 |
| `Engine/Res/Shaders/hlsl/surfel_tile_grid.{hlsl,alasset}` | 16px 栅格可视化 | **完整保留** |
| `SurfelLightingChanges.{h,cpp}` / `SurfelSurfaceOwners.{h,cpp}` / `SurfelTemporalState.h` | 真实算法的脏域、Owner 跟踪、时间基准 | 无调用后删除；若只为了 Debug，则另写简洁 fixture 输入，不保留半套旧机制 |
| `Engine/Src/Render/Features/CommonPasses.cpp/.h` | DeferredLighting 的 Surfel gather 友元/入口和材质绑定 | 移除 `RecordGather` 入口，令 deferred 不读取 Surfel 纹理 |
| `Engine/Res/Shaders/hlsl/deferred_lighting.hlsl` | Surfel irradiance 优先级 | 移除 Surfel 分支，保留 DDGI/Static Probe/IBL |
| `Engine/Src/Render/Renderer.cpp` / `Renderer.h` | Feature 创建与排队 | **保留 Feature 创建**，让 Debug/空框架可注册 |
| `Engine/Inc/Scene/Component.h` / `Engine/Inc/Assets/AssetDocument.h` | 运行时/序列化属性 | **兼容保留**，运行时未实现的旧设置明确失效 |
| `Engine/Src/Scene/{Scene,EntitySerializer,PrefabSystem}.cpp`, `Engine/Src/Assets/AssetHandlers.cpp` | 注册、Prefab/Scene 读写 | **保留读写**，允许旧资源加载；不访问已删对象 |
| `Editor/Src/Inspector/{ComponentEditorRegistration,ComponentInspectorFields}.cpp`，`Editor/Src/Inspector/ComponentEditors/SurfelGIComponentEditor.cpp` | 编辑控件 | 重排为 Debug 常用、可见状态、Legacy 折叠 |
| `Editor/Src/Automation/AutomationCaptureService.cpp` | `render.surfel_spawn_once` | 旧命令不再触发算法：明确报未支持，另加 `render.surfel_debug_load_fixture` 或显式转换为 Debug fixture 命令，不能静默成功 |
| `Engine/Inc/Render/RenderingData.h` | `_surfel_coverage` handle | 仅当新 Debug coverage 仍需要时保留，确保 reset |

### 值得保护的现有 Debug 能力

- Debug 磁盘：级联颜色、半透明/不透明、irradiance 暴露、采样数及更新年龄模式（`surfel_disk.hlsl`）。
- Coverage heatmap：`surfel_coverage_debug.hlsl` + RG R32 之类的 Debug-only 资源；显示实际 fixture 覆盖函数的输出。
- Tile grid：`surfel_tile_grid.hlsl`，纯屏幕网格，本就不需要点池。
- Debug 控件：`SurfelGIComponentEditor.cpp` 的开关、模式、筛选；可减少实现参数但不要丢 Debug 能力。
- 最小数据注入：Debug fixture 为每个点显式指定 position / normal / radius / cascade / irradiance / sample count / last update frame；自动化抓图可重复生成同样结果。

### 基线内存观察（估算，不是性能实测）

在默认 `max_surfel_count=262144`、`grid_resolution=64`、`cascade_count=5` 下，`_surfel_pool` 24 MiB、`_surfel_lighting` 20 MiB、主/Query 两套 grid-cell 各 10 MiB、主 grid 索引约 27 MiB，连同计数、调度等**主要资源约 115 MiB**。不含全部小 buffer、RT scene、RGBAHalf Gather 临时 RT 和 TwoBounce 选项。最终以 GPU allocator / RenderGraph inspector 为准。

## Target Outcome

- Surfel GI 真实算法代码不再编译、加载、分配、发射 GPU 工作；默认不向 DeferredLighting 提供 Irradiance。
- Feature/ECS/场景兼容/Inspector Debug 仍可用；用户可以打开相同项目看 Debug Disk、Tile Grid、Coverage，以及固定测试值的 irradiance/age 着色。
- 无 fixture 时画面与**未启用 Surfel 的当前引擎基线**一致，Debug 空状态正常。
- 再次引入 Surfel 时有清楚的 API 注入位置和测试工具，但不会继承不理解的旧算法实现。

## Relevant Files

完整清单见上表。**进行修改前再全局搜索** `rg -n -i "surfel|_surfel" Engine Editor`，重点检查 asset 引用、编译配置生成器和其它当前未列出的引用；旧版本里与本 zip 不一致者以本地仓库为准并记录差异。

## Milestone Overview

| 阶段 | 文件 | 独立验收出口 |
|---|---|---|
| M0 | `m0-baseline-and-freeze.md` | baseline 与风险证据、仪表/截图记录完成，未改动生产行为 |
| M1 | `m1-debug-isolation.md` | 独立 Debug fixture + disk/coverage/tile grid + no-DXR 验收成功，旧算法仍可原样开关回归 |
| M2 | `m2-remove-algorithm.md` | 旧算法分支和文件删除，GI 回退正确；默认不分配旧大 buffer、不编译/执行旧计算 |
| M3 | `m3-integration-and-validation.md` | 全平台/场景/序列化/自动化/RenderGraph 复查，Debug 功能无退化，成果汇总 |

**严格门禁：当前 Mx 未验收通过，禁止进入 Mx+1。** M1 是最核心、最不可跳过的前置里程碑。

## 全局执行规则

1. 严格区分“算法删掉”与“框架还在”。不允许保留文件名类似 `Surfel*.cpp` 但其中还留有被绕过的生产 Shader 算法、GPU 缓存和巨大 kernel 清单。
2. Debug texture/fixture source 不绑定真实光照输出。Fixture 着色必须能从 UI/日志识别为测试数据，禁止误判算法已恢复。
3. 每次改变 `RenderGraph` 声明或 Debug mesh draw，实际检查加载状态、间接绘制 Args（顶点 48、instance 正确）、深度读写以及 pass event。
4. 迁移参数可维持场景无损 round-trip；可视 UI 不得让 `_lighting_enabled` 等 Legacy 开关表现为有效却没有动作。
5. 在 `progress.md` 更新代码签名、命令、截图/捕获路径和结果；不得只写“测试通过”。
6. 不允许未经用户明确决定删除 Scene/Prefab 中的 SurfelGIComponent；保证旧场景仍可反序列化。

## Known Follow-ups

- 后续真实 Surfel 重新实现时，再引入经过数学和 CPU Reference 验证的 Placement/Query/Lighting 分期；**不在本计划做**。
- 可在本次完成后为 Debug fixture 增加拾取单个 Surfel、读取原始值、导出 JSON；不是验收阻塞项。
- 若将来统一 GI Feature API，届时再决定是否要删除 `SurfelGIComponent` 旧 Legacy 字段；本次保持向后兼容。

## Outcomes

当前为**计划草案，尚未实施**。目标验收结果由执行 Agent 在 `progress.md` 填写，不允许自行将未运行验证标记为 PASS。

## Resume Protocol

1. 先读 `README.md` 与 `progress.md`，并阅读 **仅当前** `mX-*.md`。
2. 在仓库确认最近提交、工作区差异、当前代码是否仍符合基线。差异写入 `Surprises & Discoveries`。
3. 按当前 milestone 的步骤工作；每完成一个动作及时写 `Progress / Validation / Decision Log`。
4. 只在全部 Acceptance Criteria 通过、证据可复核后，推进 Current Milestone。
5. 不能执行 GPU/Windows 实机测试时明确 `BLOCKED`，不得自行跳到下一阶段。
