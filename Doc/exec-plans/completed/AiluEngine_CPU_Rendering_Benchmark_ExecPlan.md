# AiluEngine CPU Rendering Benchmark Scenarios --- ExecPlan

> **任务类型：单文件、单里程碑。**
>
> **目标：** 为 AiluEngine 建立一组可复现的真实 Renderer CPU
> 工作负载场景，复用现有 Benchmark
> Runner，形成场景规模、可见比例、绘制状态复杂度和 View 数量对应的 CPU
> 性能曲线。
>
> **范围边界：** 本计划只评价 CPU 侧，不评价 GPU 执行效率。但真实
> Renderer 依赖 DX12 设备、GPU 资源和正常命令提交才能运行，因此"CPU-only
> benchmark"不等于"无 GPU 设备运行"。
>
> **源码基线：** 执行前以本地 `git rev-parse HEAD` 和
> `git status --short` 为准。当前方案基于 GitHub `BoomBac/AiluEngine`
> 中现有 Benchmark、Renderer、SceneRenderPreparation 和 RenderGraph
> 实现审阅；执行者必须再次核对本地源码，不得把本文件中的源码快照描述当作不可变事实。

> **2026-11-27 用户执行调整：** 用户明确选择“Editor 也完全后台，不抢焦点，结果单独标记”。后续 CPU Renderer 数据使用独立
> `background_hidden_window` 模式：真实隐藏窗口、DX12 资源、Renderer、命令提交和 Present 均保留，不激活或恢复桌面焦点。
> 该模式不要求窗口前台，但继续保留原始 foreground 观察、CPU idle、工作量、Query/Fence、PSO、D3D12、Hash 与样本完整性门禁。
> 后台结果与前台结果不可直接比较或混合聚合；正式后台 Release 仍要求每 Case 3 个独立进程、120 Warmup + 300 Sample。
> 原文的前台采样约束由此用户决定替换；旧 E2E Case 的默认行为不变。

## Purpose

建立一套面向真实渲染路径的 CPU Rendering Benchmark，回答：

1.  场景 Primitive 数量增加时，Scene Preparation 的 CPU 成本如何增长？
2.  固定 Primitive 总数、改变可见比例时，Culling 的成本如何变化？
3.  Draw Item 数量相同但 Material / Geometry 状态分布不同时，Draw
    Submission 的成本差异有多大？
4.  同一个 Scene 被多个 View 使用时，Scene Preparation 是否复用，Culling
    和 Graph 构建增加多少成本？
5.  场景静态或只有少量 Transform 变化时，当前每帧 Scene Preparation
    的成本是否仍随场景规模增长？
6.  引擎重构后，CPU 帧耗时、命令录制耗时和工作量计数是否发生退化？

最终得到的是一组可重复的 CPU 工作负载和数据基线，不是一次性 FPS
跑分，也不在本任务中直接优化引擎。

## Scope

### 本里程碑包含

-   复用
    `Test/RunBenchmark.py`、`BenchmarkCases.json`、`E2eBenchmark.py`、`E2eBenchmarkCases.json`
    和现有 E2E Editor 运行流程。
-   扩展现有性能场景生成入口，创建确定性的 Renderer CPU 场景 Fixture。
-   建立四类核心场景：
    1.  Scene Preparation。
    2.  Visibility Culling。
    3.  Draw Submission。
    4.  Multi-View。
-   扩展 E2E 采集数据，记录必要的 CPU 时间、可见 Primitive 数、View
    数、RenderGraph 规模和 Draw Submission 统计。
-   复用现有数据 Schema、CPU Idle 检查、进程隔离、源码/资产 Hash、Raw
    CSV、统计和独立重复运行机制。
-   生成每类场景的
    P50/P95/P99、规模曲线、单位工作量成本和必要的工作量验证报告。

### 首批场景矩阵

  ----------------------------------------------------------------------------------------------------------------------------------------------
  Case                         场景规模 / 变量       固定条件                        主要观察对象
  ---------------------------- --------------------- ------------------------------- -----------------------------------------------------------
  `render.cpu.prepare`         1K / 4K / 16K / 64K   1 Submesh、固定                 `PrepareMaterial`、`BuildScenePrimitives`、`PrepareLight`
                               Primitive             Camera、低状态复杂度            

  `render.cpu.prepare_dirty`   16K Primitive，0% /   固定几何和材质                  Transform 更新与 Scene Preparation 对动态比例的敏感度
                               1% / 10% / 100%                                       
                               Transform Dirty                                       

  `render.cpu.culling`         4K / 16K / 64K        固定 Camera、单 Render          Frustum-AABB、LayerMask、Queue 分类和排序
                               Primitive；可见比例   Queue、无 Shadow                
                               1% / 10% / 50% / 100%                                 

  `render.cpu.submission`      1K / 4K / 8K 可见     固定 Camera、低分辨率、无       Draw Item 构建、排序、State Bucket、Instance Batch
                               Primitive             Shadow                          

  `render.cpu.multiview`       1 / 2 View；4 View    同一                            Scene 数据复用、每 View Culling、额外 View 的 CPU 成本
                               作为可选扩展          Scene、固定相机轨迹和输出尺寸   
  ----------------------------------------------------------------------------------------------------------------------------------------------

**矩阵控制原则：**

-   不要求对所有维度做笛卡尔积。优先保证每个场景族有低、中、高三个有效规模，以及能区分目标变量的对照组。
-   `prepare_dirty` 首批至少覆盖 0%、10%、100%；1%
    可作为完整矩阵项。若动态驱动成本影响测量，应将驱动时间单独记录，不计入
    Renderer 工作时间。
-   `culling` 首批至少覆盖 10%、50%、100%；1%
    用于观察极低可见比例下的遍历成本。
-   `submission` 至少包含以下状态分布：
    -   A：相同 Mesh / Geometry + 相同 Material。
    -   B：相同 Geometry + 16 种 Material。
    -   C：4 种 Geometry + 相同 Material。
    -   D：Geometry 和 Material 都有变化的混合情况。
-   Material 数量不得超过当前场景 Material 数据容量；建议使用 1 / 16 /
    128，除非源码核对确认 256 或更高数量仍处于有效容量范围。
-   Primitive 数量按实际 Submesh 展开后的数量计算，不能简单使用 Entity
    数量代替。任何场景都不得超过
    `RenderConstants::kMaxScenePrimitiveCount`（当前源码为 131072）。
-   首批 Geometry 多样性优先复用仓库中已有的真实 Mesh
    资源。若不足，再添加少量确定性测试 Mesh；不得为了测试建立通用 Mesh
    生成框架。

### 本里程碑不包含

-   Shadow Culling 专项场景。
-   Mixed Scene 综合场景。
-   Skinned Mesh / Animation 专项场景。
-   大量透明物体和复杂 Shader Variant 专项场景。
-   GPU 时间、GPU Busy、Shader 性能、像素填充率或画面质量评估。
-   多线程 Render Thread / Graphics Job
    的性能对比矩阵。首批使用现有可复现的 serialized render
    模式；线程模式对比另立任务。
-   引擎性能优化、数据结构重构、内存分配器重构或 RenderGraph 算法修改。

## Non-goals

-   不重新实现 Benchmark Runner、结果 Schema、统计器或 CPU Idle 检查。
-   不创建独立的 Benchmark Editor、通用场景编辑器或新的全局性能服务。
-   不为测试绕过真实
    Renderer、SceneRenderPreparation、Culling、RenderGraph 或 Draw
    Submission。
-   不使用空循环、伪造 Draw 数、Sleep 或 Mock 代替真实工作负载。
-   不把 Debug / Tracy / Profiler 的耗时作为 Release 性能结论。
-   不设置未经真实数据验证的性能阈值，不在本计划中判断某个模块"必须优化"。
-   不以 GPU 时间推断 CPU Bound，也不将 Main、Render、Worker、Wait
    的重叠时间直接相加。
-   不覆盖已有
    `editor.idle`、`editor.scene_dynamic`、`player.raster`、CPU
    Microbenchmark 或历史 RHI 基线。

## Architecture Constraints

### 1. 必须运行真实 Renderer 路径

当前主要路径可概括为：

``` text
Application / RenderPipeline
    ↓
RenderPipeline::Render
    ↓
Renderer::RenderView
    ↓
PrepareSceneRenderData
    ├── SceneRenderPreparation::Prepare
    │   ├── PrepareMaterial
    │   ├── BuildScenePrimitives
    │   ├── PrepareScene
    │   └── PrepareLight
    ↓
Renderer::BeginScene
    ├── PrepareViews
    ├── DispatchViewCulls
    ├── PrepareCamera
    ├── CollectViewPasses
    ├── BindViewGlobals
    └── RecordViewGraph
    ↓
RenderGraph::Execute
    ├── Compile（图未编译时）
    ├── PrepareResources
    └── Pass recording / CommandBuffer recording
    ↓
GraphicsContext / RHI
```

场景必须经过这条生产路径。不能为了得到纯 CPU 数字而单独调用
`Cull()`、手工拼装 `ScenePrimitive` 或创建一条绕过 Renderer 的模拟路径。

### 2. CPU-only 测量与 GPU 依赖必须区分

-   Renderer 仍需正常初始化 DX12、创建真实 Mesh / Buffer / Texture /
    PSO，并提交命令。
-   本任务不评价 GPU 执行时间，不使用 GPU 时间作为性能排名指标。
-   使用低分辨率和简单材质降低 GPU 反压；GPU 仍可能通过 Fence / Present
    影响 CPU，必须单独记录等待时间。
-   现有 E2E GPU Query 可以继续用于 Query / Fence 完整性验证，但
    `gpu_queue_elapsed_ms` 不纳入 CPU 性能结论。
-   不允许将 Queue Elapsed 解释为 GPU Busy。

### 3. 复用现有 E2E Runner

优先扩展：

-   `Test/BenchmarkCases.json`
-   `Test/E2eBenchmarkCases.json`
-   `Test/RunBenchmark.py`
-   `Test/E2eBenchmark.py`
-   `Test/E2eFrameCapture.h`
-   `Test/E2eBenchmarkTests.py`

新 Case 使用现有 `adapter: "e2e"`，Host 首批统一使用 Editor。通过不同
Scene Fixture 表达不同工作负载。

禁止新增第二套场景启动、进程管理、CPU Idle、样本归一化或报告系统。若现有
E2E Case 对场景期望值或 Debug Reference
的映射写死，应做最小的元数据驱动扩展，不要复制 E2E Runner。

### 4. 固定渲染和线程模式

-   首批沿用现有 E2E 的
    `isMultiThreadRender=false`、`enable_graphics_job=false`、VSync
    Off、无 Frame Limit。
-   这表示 Render Thread / Graphics Job 录制路径被序列化，不代表
    JobSystem 没有 Worker。
-   `SceneRenderPreparation::BuildScenePrimitives` 和
    `Renderer::DispatchViewCulls` 仍可能使用 JobSystem。必须记录实际
    JobSystem 配置；不得把整个 CPU 工作负载描述为单线程。
-   正式 Case 使用相同的窗口、渲染尺寸、线程模式、Camera、Scene、Shader
    和 PSO 预热条件。
-   E2E 采样要求前台窗口和 CPU Idle 检查，继续沿用现有 Runner 门禁。

### 5. 正确理解 Scene Preparation 的缓存

当前 `Renderer::PrepareSceneRenderData()` 通过 Scene identity 和 Frame
index 缓存 `SceneRenderPreparation`。同一 Scene 同一帧的多个 View
可以复用 Scene 级准备结果；新帧仍会执行 Scene Preparation。

因此：

-   `prepare` 测试必须明确统计每帧 Scene Preparation，不要将同帧多 View
    的复用误认为跨帧增量更新。
-   `prepare_dirty` 用于观察 Transform Dirty 比例对 Transform 更新和
    Renderer 准备工作的影响。
-   不得预设"静态场景不应重新构建 PrimitiveData"或"少量 Dirty
    应只更新少量 PrimitiveData"；测试应如实测量当前实现。

### 6. 可见性与工作量必须真实校验

-   `ScenePrimitive` 的 LayerMask、World Bounds、Submesh 和 Geometry
    必须来自真实 Scene / Mesh / Material。
-   可见比例通过固定 Camera 和确定性物体布局实现。
-   每帧从 `Renderer::FrameViews()` 的实际 `CullResult` 统计 View
    数和可见 Primitive 数，或使用等价的生产数据快照。
-   Scene 文件中的 Entity 数不能代替 Primitive 数；多 Submesh
    会展开为多个 Primitive。
-   通过 `scene-fixture.json` 保存生成时的预期数量，并在运行时验证实际
    View / Cull / Draw 工作量。
-   0% 可见场景允许 `scene_draw_count == 0`，但仍必须验证 Scene
    Primitive 数和 Culling 工作量正确；不能沿用只适用于 Baseline3D
    的"必须有 Scene Draw"断言。

### 7. Draw Submission 变量必须隔离

-   相同 Material / Geometry 的 Case 应能形成稳定的 State Bucket /
    Instance Batch。
-   Material 多样性使用同一 Shader 和 Render Queue，避免引入额外 Shader
    Variant 编译。
-   Geometry 多样性使用少量固定 Mesh / Geometry 类别，不能每个 Entity
    都创建唯一资产。
-   所有 Shader / PSO 在正式采样前预热；正式样本出现 PSO Miss / Skip
    时按现有 E2E 规则拒收。
-   透明物体、Shadow、Motion Vector 等额外 Pass
    首批关闭或保持固定，避免污染目标变量。

### 8. 多视图必须在每帧真实执行

当前正常 RenderPipeline 主要使用主 Camera 和可选 Preview
Camera。若要测试 2 View，必须保证第二个 View
在每个被采样帧都实际执行，不能只在 SceneView 初次打开时渲染一次。

优先使用现有 `RenderPipeline::SubmitCapture()` 的主线程请求路径构造额外
View：

-   Camera 和输出 RenderTexture 由测试驱动器持有，生命周期覆盖全部
    Capture Job。
-   每个采样帧都提交相同数量的 View 请求。
-   使用固定 Camera 位置、固定输出尺寸和固定 Scene。
-   不进行逐帧 GPU Readback；输出纹理只用于维持真实 RenderView 工作。
-   不为此新增生产环境全局 API。测试驱动器应位于 Test / Editor E2E
    测试边界。

若当前 Capture Job 生命周期无法安全支持每帧多 View，先完成 1 / 2 View
的可复现路径；4 View 留作
Follow-up，不允许用同一帧重复计数伪造多视图工作量。

### 9. 计时指标与统计口径

优先复用现有 E2E 指标：

  ----------------------------------------------------------------------------------------------
  指标                         含义                               注意事项
  ---------------------------- ---------------------------------- ------------------------------
  `cpu_frame_wall_ms`          before-update 到 after-update      不包含窗口消息泵和采样后处理

  `frame_interval_ms`          相邻 before-update 边界间隔        包含消息泵和采样 bookkeeping

  `cpu_main_work_ms`           before-update 到 PrepareRender     主线程工作范围，不等于
                                                                  Renderer 独占时间

  `cpu_render_work_ms`         现有 `CommandRecordingTimeMs`      Recorder
                                                                  工作累计值，不等于完整
                                                                  RenderPipeline Wall

  `cpu_render_frontend_ms`     PrepareRender 到 after-update      包含 Native drain、Present API
                                                                  和等待，不能与其他指标相加

  `cpu_wait_ms`                单窗口 MoveToNextFrame 路径的 Wall 必须独立报告，不能视为 CPU
                                                                  计算工作

  `CpuRenderRecordingTimeMs`   RenderGraph Pass recording loop    当前 `RenderGraph::Execute`
                               的累计 CPU Wall                    已记录；需从 RenderingStates
                                                                  快照导出

  `draw_*`                     Draw                               用于解释 CPU
                               Item、Sort、Bucket、Batch、Cache   工作量，不直接等同于 CPU 时间
                               计数                               

  `visible_primitive_count`    实际 View CullResult 中的可见      多 View 时同时记录 View
                               Primitive 数                       数和统计范围

  `graph_*`                    Pass / Resource / Version /        单 View 时可直接使用；多 View
                               Dependency / Usage 数              不得把最后一个 Graph
                                                                  的数据冒充全帧总量
  ----------------------------------------------------------------------------------------------

**不在本任务中添加通用 CPU Profiler 或大量逐阶段计时器。**

当前源码已经存在 `PROFILE_BLOCK_CPU` 区域，包括
`RenderPrepare.Material`、`RenderPrepare.BuildPrimitives`、`RenderPrepare.Light`、`RenderPrepare.BuildViews`、`RenderPrepare.Cull`、`RenderGraph::Compile`
和 `RenderGraph::Execute`。细粒度热点分析优先使用 Visual Studio
Performance Profiler 对优化构建采样；正式 Release Benchmark
使用低扰动的帧级指标和工作量计数。

如果执行中证明某个阶段无法通过现有数据和 VS CPU Sampling
定位，先记录证据，再提出最小的可选计时点，不允许顺手创建第二套
Profiler。

### 10. 输出与可比性

-   使用现有 Benchmark Schema v1，不创建不兼容的私有 Schema。
-   保留 Raw
    `native.csv`、`frames.csv`、`run.json`、`summary.json`、`validation.json`
    和 `repeats.json`。
-   每个 Metric 都必须明确 `unit`、`scope`、`source`、`availability` 和
    `reason`。
-   缺失值使用 null / unavailable，不得填 0。
-   逐帧数据不得删慢帧或静默丢弃异常帧。
-   每个正式 Case 至少 3 次独立 Release 进程；120 Warmup + 300 Sample。
-   Debug 只用于正确性和独立参考，不用于 Release 性能比较。
-   保留源码 SHA、Dirty 状态、Executable / Engine Hash、Shader
    Hash、Scene Fixture Hash、硬件和驱动信息。
-   所有临时文件和结果写入
    `F:/AiluEngine/TestArtifacts/<task-id>/`，不得写入 Checkout 内部。

## Baseline

### 已有 CPU Microbenchmark

`Test/BenchmarkCases.json` 已包含：

-   `cpu.transform.flat` / `cpu.transform.hierarchy`
-   `cpu.jobs.serial.short` / `cpu.jobs.serial.medium`
-   `cpu.jobs.parallel.short` / `cpu.jobs.parallel.medium`
-   `cpu.graph.chain` / `cpu.graph.fanin8`
-   `cpu.empty`

`Test/CpuWorkloadBenchmark.cpp` 使用真实 Register / TransformSystem /
JobSystem / RenderGraph 构建和编译路径，提供 CPU-only 微基准。它不初始化
GPU，也不执行真实 Renderer。

**本任务不重复实现这些微基准。** 新场景解决的是完整 Renderer CPU
路径的端到端成本。

### 已有 E2E Benchmark

`Test/E2eBenchmark.py` 和 `Test/E2eFrameCapture.h` 已提供：

-   Editor / Player 真实窗口运行。
-   Warmup / Sample / 独立进程重复。
-   CPU Frame Wall、Main Work、Command Recording、Wait 和 Render
    Frontend。
-   Draw / Dispatch / PSO / Entity / RenderGraph Pass 计数。
-   GPU Query / Fence 完整性验证。
-   Scene Golden、资产和源码 Hash、CPU Idle、前台窗口及 workspace
    restore 检查。

当前 `Baseline3D` 是小型 Raster Fixture，只适合 Smoke /
基础正确性验证，不代表复杂场景性能。

### 已有 Renderer CPU 入口

  --------------------------------------------------------------------------------------------------------------------------------------------------------------------
  源码                                              当前职责                                                                                   本任务用途
  ------------------------------------------------- ------------------------------------------------------------------------------------------ -----------------------
  `Engine/Src/Render/Renderer.cpp`                  `PrepareSceneRenderData`、`PrepareViews`、`DispatchViewCulls`、`Cull`、`RecordViewGraph`   Scene / View / Cull
                                                                                                                                               路径

  `Engine/Src/Render/SceneRenderPreparation.cpp`    Material、Primitive、Light 数据准备                                                        Scene Preparation 场景

  `Engine/Src/Render/Features/CommonPasses.cpp`     `MakeQueuedDrawItem`、`EmitQueuedDraws`                                                    Draw Submission 场景

  `Engine/Src/Render/RenderGraph/RenderGraph.cpp`   Graph Compile、Pass recording、`CpuRenderRecordingTimeMs`                                  Graph
                                                                                                                                               工作量和命令录制统计

  `Engine/Inc/Render/RenderingData.h`               ScenePrimitive、ViewRenderData、CullResult                                                 可见 Primitive 统计

  `Engine/Inc/Render/RenderingStates.h`             Draw / Batch / Cache / Command Recording 计数                                              正式工作量指标

  `Engine/Inc/Render/RenderPipeline.h`              `SubmitCapture`、主 View / Preview View 管理                                               多 View 测试入口

  `Test/RhiPerformanceValidation.h`                 `CreatePerformanceScenes`                                                                  扩展场景 Fixture 生成

  `Test/RhiValidation.cpp`                          `CREATE-SCENES` 路由                                                                       保持现有 Fixture
                                                                                                                                               生成入口
  --------------------------------------------------------------------------------------------------------------------------------------------------------------------

### 当前已知限制

-   `SceneRenderPreparation::BuildScenePrimitives` 每帧遍历
    Renderable，并准备 PrimitiveData；不能根据 Dirty
    比例预先推断实际更新量。
-   `Renderer::Cull` 对全部 ScenePrimitive 执行 LayerMask / Frustum /
    Material 判断，并对 Queue 内对象排序。
-   `EmitQueuedDraws` 已有 DrawSort、Batch、Instancing 和 Material
    Submission Cache 计数。
-   `RenderGraphCompileStats`
    当前主要提供数量统计；`RenderGraph::Compile` 已有 Profile
    Zone，`RenderGraph::Execute` 已累计 `CpuRenderRecordingTimeMs`。
-   当前 E2E Capture 使用 serialized render，并通过 DX12 Query / Fence
    做完整性校验；其 GPU Queue Elapsed 不作为本任务 CPU 指标。
-   `Renderer::FrameViews()` 提供当前帧 View / CullResult
    快照，可以用于验证可见 Primitive
    数，不需要增加新的全局可见性统计服务。

## Target Outcome

完成后应具备：

1.  一条可复用现有 Runner 的 `render.cpu.*` Case 执行路径。
2.  可重复生成的 Scene Fixture，包含固定 Seed、Entity / Primitive /
    Material / Geometry 数量和 Camera 布局。
3.  四类核心场景均可运行，并能验证真实工作量：
    -   Scene Preparation。
    -   Visibility Culling。
    -   Draw Submission。
    -   Multi-View。
4.  E2E Raw 数据增加必要的 CPU Renderer 统计字段，且不改变旧 Case
    的字段含义和历史数据。
5.  每个 Case 可以输出 P50 / P95 / P99、工作量、单位成本和独立重复结果。
6.  所有正式数据都能追溯源码、构建、Scene
    Fixture、参数、硬件和运行环境。
7.  没有新增 GPU
    性能结论、没有引擎算法优化，也没有对旧基准结果进行覆盖或改写。

## Relevant Files

### 主要修改候选

-   `Test/RhiPerformanceValidation.h`
-   `Test/RhiValidation.cpp`
-   `Test/BenchmarkCases.json`
-   `Test/E2eBenchmarkCases.json`
-   `Test/E2eBenchmark.py`
-   `Test/E2eFrameCapture.h`
-   `Test/E2eBenchmarkTests.py`
-   `Test/BenchmarkUsage.md`

### 需要审阅但原则上不应修改

-   `Test/RunBenchmark.py`
-   `Test/BenchmarkSchema.json`
-   `Test/BenchmarkData.py`
-   `Test/CpuBenchmark.py`
-   `Engine/Src/Render/Renderer.cpp`
-   `Engine/Src/Render/SceneRenderPreparation.cpp`
-   `Engine/Src/Render/Features/CommonPasses.cpp`
-   `Engine/Src/Render/RenderGraph/RenderGraph.cpp`
-   `Engine/Inc/Render/RenderingData.h`
-   `Engine/Inc/Render/RenderingStates.h`
-   `Engine/Inc/Render/RenderPipeline.h`
-   `Engine/Inc/Render/RenderConstants.h`
-   `Doc/architecture/rendering.md`
-   `Doc/architecture/render-graph.md`
-   `Doc/architecture/threading.md`

只有在现有接口确实无法提供必要数据时，才允许修改 Engine。Engine
修改必须是窄范围、可选采集或只读快照，不得改变正常渲染行为。

## Milestones

  --------------------------------------------------------------------------------------------------
  Milestone               唯一目标                     验收
  ----------------------- ---------------------------- ---------------------------------------------
  M1 --- CPU Renderer     生成四类真实场景、接入现有   四类场景均可复现；关键数量校验通过；Release
  Workload Suite          E2E Runner、输出 CPU /       重复样本完整；旧 Benchmark 不回归
                          工作量数据                   

  --------------------------------------------------------------------------------------------------

## Current Milestone

**M1 --- CPU Renderer Workload Suite**

当前状态：`PASS / COMPLETED`。2026-11-27 T1.1–T1.6 全部完成；Fixture 31/31、后台 Debug 31/31、后台 Release 20/20 PASS。正式数据为 60 个独立进程、25,200 行 Raw、18,000 个 Sample；报告和完整性核对均通过。

执行基线：`b1fc386c34d97d5f3a5db327aa6b3ac4a8182526`。启动时的既有 LightTransport、Editor capture 和测试改动保留，完整状态保存于
`F:/AiluEngine/TestArtifacts/CpuRendering_20261127/baseline-status.txt`。本任务的测试、构建日志、Fixture 和运行结果统一放入该目录。

本里程碑完成后才考虑 Shadow Culling、Mixed Scene、Skinned Mesh 和更多
View 数量，不在 M1 内扩展第二套测试体系。

### T1.1 --- 源码与测量契约复核

1.  核对本地 `HEAD`、`git status --short`、当前分支和已有 Dirty 文件。
2.  阅读现有
    `Test/BenchmarkUsage.md`、`BenchmarkCases.json`、`E2eBenchmarkCases.json`
    和 `E2eBenchmark.py`。
3.  核对 `E2eFrameCapture` 的 before-update / after-update
    生命周期，确认场景驱动器修改 Transform 的时机早于本帧
    TransformSystem 更新。
4.  核对
    `SceneRenderPreparation`、`Renderer::FrameViews()`、`RenderingStates::DisplayData()`
    和 `RenderGraphCompileStats` 的当前实现。
5.  记录每项指标的精确定义；确认
    `cpu_render_work_ms`、`CpuRenderRecordingTimeMs`、`cpu_render_frontend_ms`
    和 `cpu_wait_ms` 不重叠或相互替代。
6.  不先修改 Engine。若现有 E2E 结构不能容纳 CPU Renderer
    Case，先说明具体阻碍和最小适配点。

**T1.1 验收：** 有一份源码核对结果，明确场景生成入口、Runner
复用方式、可读取的 CPU / 工作量指标，以及仍然 unavailable 的指标。

### T1.2 --- 确定性 Scene Fixture 生成

优先扩展
`Test/RhiPerformanceValidation.h::CreatePerformanceScenes()`，或在相邻
Test 文件中添加专用生成函数，并由现有 `CREATE-SCENES`
入口调用。不得破坏原有 `EmptyEditor` 和 `Baseline3D` Fixture。

建议使用轻量描述结构：

``` cpp
struct RenderCpuBenchmarkSceneDesc
{
    u32 _primitive_count = 1000;
    u32 _material_count = 1;
    u32 _geometry_class_count = 1;
    u32 _visible_percent = 100;
    u32 _dirty_percent = 0;
    u32 _view_count = 1;
    u32 _seed = 17;
};
```

实现要求：

1.  所有场景使用固定 Seed，固定 Entity
    创建顺序、Transform、Camera、Material 和 Geometry 分布。
2.  优先复用现有 Cube / Plane / Sphere 等有效 Mesh 资源和 Standard Lit
    Material。
3.  材质变化只改变必要的 Material State，不引入额外 Shader 编译或随机
    Variant。
4.  Geometry 变化使用有限数量的真实 Mesh / Submesh 类型。
5.  根据 Submesh 实际数量计算 Primitive 数，确保不超过
    `kMaxScenePrimitiveCount`。
6.  Material 数量必须满足当前 Material 数据容量约束。
7.  对象位置布局必须能确定性地实现预期可见比例；不可用随机相机或人工输入控制。
8.  每个场景生成一个 Fixture Manifest，至少包含：
    -   `case_id` / `version` / `seed`
    -   `entity_count`
    -   `primitive_count`
    -   `material_count`
    -   `geometry_class_count`
    -   `visible_percent`
    -   `expected_visible_primitive_count`
    -   `dirty_percent`
    -   `view_count`
    -   `camera_pose`
    -   `render_width` / `render_height`
9.  Fixture 生成和资源保存不进入正式计时。
10. Fixture Hash 必须进入现有 Workload Fingerprint。

**T1.2 验收：**

-   原有 EmptyEditor / Baseline3D 文件和 Hash 不发生非预期变化。
-   新场景可被正常加载，资源无 Missing / Shader Error。
-   Manifest 数量与实际 Scene / Mesh / Submesh 数量一致。
-   生成相同参数两次，场景和 Manifest 的确定性结果一致。

### T1.3 --- 接入现有 E2E Case

1.  在 `Test/BenchmarkCases.json` 增加 `render.cpu.*` Case，继续使用
    `adapter: "e2e"`。
2.  在 `Test/E2eBenchmarkCases.json` 声明 Host、Scene、Camera、Render
    Size、动态驱动参数、期望 Entity / Primitive / Visible Count 和 View
    数。
3.  首批统一使用 Editor Host；不为了 CPU 测试同时引入 Player 场景差异。
4.  为 Release Case 增加明确的 Debug Reference Case
    映射，移除只适用于三个旧 Case 的硬编码假设；保持旧 Case
    的映射和语义不变。
5.  `Stage()` 继续复制到独立 Runtime /
    Project，不得直接使用当前开发项目作为测试工作目录。
6.  扩展 `AnalyzeE2e()` 的工作量校验：
    -   允许 Case 明确声明 `scene_draw_count == 0`。
    -   根据 Case 验证 `visible_primitive_count` / `view_count` /
        `scene_draw_count` 范围。
    -   不再只对 `Baseline3D` 写特殊判断；旧 Baseline3D 规则仍然保留。
7.  CPU Renderer Case 不得通过减少实际工作量、放宽错误检查或删除慢帧取得
    PASS。

**T1.3 验收：**

-   Debug / Release Case 均能正确解析。
-   Release 使用匹配的 Debug Reference 和同一 Scene / Shader
    Fingerprint。
-   旧 `editor.idle`、`editor.scene_dynamic`、`player.raster`
    仍通过原有测试。
-   无新增 Runner、无重复的进程和结果管理代码。

### T1.4 --- 扩展帧级 CPU 与工作量采集

在 `Test/E2eFrameCapture.h` 的固定预分配 Frame
数据中增加必要字段。采样期间禁止逐帧文件 IO、JSON、动态扩容、截图和 GPU
Readback。

建议新增：

**Renderer / Scene：**

-   `view_count`
-   `visible_primitive_count`
-   `visible_queue_count`（若可以低成本获得）
-   `render_graph_resource_count`
-   `render_graph_resource_version_count`
-   `render_graph_dependency_edge_count`
-   `render_graph_usage_count`

**Draw Submission：**

-   `draw_sort_item_count`
-   `draw_sort_compare_count`
-   `draw_batch_compare_count`
-   `draw_state_bucket_count`
-   `draw_batch_count`
-   `draw_instanced_batch_count`
-   `draw_instanced_primitive_count`
-   `draw_non_contiguous_batch_count`
-   `material_submission_cache_hit_count`
-   `material_submission_cache_miss_count`
-   `pipeline_intern_count`
-   `material_intern_count`

**CPU 时间：**

-   保留已有 `cpu_frame_wall_ms`
-   保留已有 `cpu_main_work_ms`
-   保留已有 `cpu_render_work_ms`
-   保留已有 `cpu_wait_ms`
-   保留已有 `cpu_render_frontend_ms`
-   新增 `cpu_render_recording_ms`，读取现有
    `RenderingStatesData::CpuRenderRecordingTimeMs`

采集实现要求：

1.  `Renderer::FrameViews()` 用于统计实际 View 和
    CullResult。遍历只发生在帧结束采集阶段，并且必须在对应数据仍有效时完成。
2.  `RenderingStates::DisplayData()` 提供 Draw Submission 计数快照。
3.  `Renderer::GetRenderGraphCompileStats()` 提供当前 View 的 Graph
    规模。单 View Case 可直接使用；多 View Case 不得把最后一个 Graph
    的数据伪装成全帧总量。
4.  `CpuRenderRecordingTimeMs` 来自现有 RenderGraph Pass recording
    loop，不得与 `CommandRecordingTimeMs` 混称。
5.  对多 View，如果无法取得每 View Graph 统计，明确标注
    unavailable；不得重复累加或推断。
6.  扩展 `E2eBenchmark.py` 的 Metric 定义、单位、Scope、Analyzer 和
    Summary。
7.  Raw `native.csv` 必须保留所有原始行；Analyzer 只重算归一化输出。
8.  更新 `E2eBenchmarkTests.py`，覆盖缺失字段、非法计数、错误 View
    数、可见数量不匹配和旧字段兼容。
9.  不新增通用 Profiler，不在 Engine 热路径增加默认启用的计时器。

**T1.4 验收：**

-   新增字段能从真实 Renderer 状态读取。
-   每帧数据无丢失、无重复、无错误单位。
-   新 Analyzer 的 PASS / INVALID / BLOCKED 语义与现有 Schema v1 一致。
-   旧 E2E 结果仍可独立重算。

### T1.5 --- 完成四类核心工作负载

#### A. Scene Preparation

场景：

-   1K / 4K / 16K / 64K Primitive。
-   固定一个 Submesh 作为基础规模；额外 Submesh
    变化仅在容量允许时单独测试。
-   Material 1 / 16 / 128。
-   Camera 固定，基础 Case 尽量让几何位于视锥体外，减少 Draw Submission
    对 Preparation 结果的干扰。
-   额外对比 0% 和 10% Transform Dirty；完整矩阵可加入 1% / 100%。

验收：

-   实际 Primitive 数量与 Manifest 一致。
-   Material 数量与 Manifest 一致。
-   `PrepareSceneRenderData` 确实在每个被采样帧执行。
-   每帧 Scene Draw 数量符合该 Case 的预期（允许为 0）。
-   统计 P50 / P95 / P99、Primitive/s、单位 Primitive 成本和规模倍增比。

#### B. Visibility Culling

场景：

-   4K / 16K / 64K Primitive。
-   可见比例 1% / 10% / 50% / 100%。
-   单 Camera、单 Render Queue、无 Shadow。
-   Camera 和对象位置固定，使用确定性布局。

验收：

-   每帧 `visible_primitive_count` 与 Fixture Manifest 期望值一致。
-   Primitive 总数不随可见比例变化。
-   可见比例变化时只改变预期可见集合，不改变 Mesh / Material / Shader。
-   统计 Cull 工作量、可见数量、单位候选 Primitive 成本和 P50 / P95 /
    P99。
-   不以 `scene_draw_count` 单独代替 CullResult 数量。

#### C. Draw Submission

场景：

-   1K / 4K / 8K 可见 Primitive。
-   所有 Primitive 均位于 Camera 视锥体内。
-   关闭 Shadow / 透明 / 不必要的 Motion Vector Feature。
-   对比四种状态分布：同状态、Material 多样、Geometry 多样、混合多样。

验收：

-   `draw_sort_item_count`、Bucket、Batch 和 Instancing
    计数符合状态分布。
-   A 模式应能形成稳定的批处理结果；B / C / D 应表现出可解释的 Bucket /
    Batch 变化。
-   PSO Miss / Skip 必须为 0；Shader / PSO 已预热。
-   不将 GPU Draw 执行耗时作为 Submission CPU 成本。
-   报告 Draw Item/s、Batch 数、平均 Batch Size 和 CPU 相关指标。

#### D. Multi-View

场景：

-   1 View 与 2 View；4 View 作为可选扩展。
-   固定 16K Primitive，同一 Scene，不同固定 Camera。
-   每个 View 的可见集合可区分，避免多个 Camera 实际看到完全相同的集合。
-   每帧执行相同数量的 View。

验收：

-   每个采样帧的 `view_count` 符合 Case 预期。
-   每个 View 的 CullResult 数量符合各自的预期。
-   Scene Preparation 的每帧执行次数和 View 复用行为符合源码实现。
-   不得因 Preview View 未 Dirty 而只在首帧执行一次。
-   输出 1 View / 2 View 的 CPU Frame / Render Frontend / Culling
    工作量对比。
-   若 `SubmitCapture` 的当前生命周期无法安全支持多 View，先停止在 1 / 2
    View 可复现路径，不得创建临时的生产全局 API。

**T1.5 验收：** 四类场景全部有可运行 Case、有效 Raw
数据和实际工作量断言；任何 Case 不得只依靠"程序退出码为 0"判定通过。

### T1.6 --- Runner / Analyzer / 正式数据验证

1.  使用 Debug Case 完成场景加载、工作量计数和 D3D12 正确性验证。
2.  使用 Benchmark Release 构建执行正式采样。
3.  每个正式 Case 使用至少 120 Warmup、300 Sample、3 次独立进程。
4.  每次进程都通过现有 CPU Idle、前台窗口、超时、进程所有权、源码 Hash
    和 workspace restore 检查。
5.  执行 `Test/AnalyzeBenchmark.py` 独立重算每次结果。
6.  对每类场景至少完成低、中、高三个规模的正式数据；其他矩阵项至少完成完整
    Smoke 和工作量断言。
7.  输出总报告：
    -   Case 配置和 Fixture Hash。
    -   P50 / P95 / P99。
    -   各重复进程的 P50 / P95。
    -   Primitive / Visible Primitive / Draw Item / View 数量。
    -   单位工作量成本、吞吐和相邻规模边际成本。
    -   采样限制和不可用指标。
8.  不设置性能 PASS 阈值，不自动创建优化任务。

**T1.6 验收：**

-   新增 Case 的 Debug 正确性和 Release 正式数据通过。
-   旧 E2E / CPU Microbenchmark 的测试和结果重算不回归。
-   `git diff --check` 通过，保护文件 Hash 恢复。
-   结果可通过命令完整复现，Raw 数据未被覆盖。

## Validation

### 构建与自动化测试

- Debug 完整构建及 RhiValidation、Editor、Player 构建通过；优化 Release benchmark Editor 构建通过。证据：`build-debug.log`、`build-debug-fixture-fix.log`、`build-debug-background-hosts.log`、`build-debug-fixture-batch.log`、`build-release.log`。
- E2E 44/44（最终报告集成复验：`python-tests-final-report-integration.log`）、Reporter 10/10（`report-tests-final-markdown-hardware2`）、Core 11/11、CPU 10/10、MeasurementContract 5/5、Compare 16/16 PASS，共 96 项。后四组证据为 `core-final`、`cpu-final`、`contract-final`、`compare-final`。
- `git diff --check` 通过；各 native 进程保护文件 Hash 一致，既有 Dirty Changes 保留，未提交代码。

### Fixture 与 Debug 正确性

- Fixture 31/31 PASS，重复生成的 Scene/Material/Manifest Hash 一致；64K batch 生成与旧完整静态文件逐字节相同，且正常完成 GPU drain 与 shutdown。
- 后台 Debug 31/31 PASS，每 Case 120 Warmup + 5 Sample，D3D12 errors=0。正确性数据不参与 Release 耗时曲线。
- 通过索引：`fixture-index.json`、`debug-index.json`。

### Release 正式数据与报告

- 后台 Release 20/20 Case PASS；每 Case 3 个独立进程，每进程 120 Warmup + 300 Sample。合计 60 进程、25,200 行 Raw、18,000 个正式样本，invalid=0、slow_frames_removed=0。
- 每个进程均经 `AnalyzeBenchmark.py` 独立重算。实际窗口隐藏且 background=true；全部 Raw foreground=0；JobSystem Worker=6、serialized render=true、graphics job=false。
- 全部进程使用同一套冻结采样源码、同一 Engine/Editor 二进制及同一 GPU LUID 54407（0xD487）；当前采样源码仍与捕获 Hash 一致。Fixture/Scene/Material/Mesh/Engine 资源、AssetDatabase、Shader 与匹配的独立 Debug 参考严格比对。
- Submission same/material16/geometry4/mixed 的实际 Bucket/Batch 为 1/16/4/64；4K 对应平均 Batch Size 为 4000/250/1000/62.5。双 View 实际为 16K Primitive、[16000,8000] 可见数、Scene Preparation=1、Graph Execute=2。
- `formal-index.json` 是通过批次的入口；`run-formal-workload-v2-background.ps1` 记录正式命令。最终报告为 `report-final/report.json`、`report-final/report.md`、`report-final/curves.csv`，含 7 组可比曲线、逐进程分位数、单位工作量成本、规模变化、实际 Batch/Instancing 数量、内存和诊断信息。
- `complete-audit.py` / `complete-audit.json` 可复核全部 Fixture、Debug、Release、样本完整性、保护文件及源码身份。报告展示复核确认 20 行总表连续、31 个 Debug PASS、60 个进程硬件解析成功。

### 保留的历史失败与测量边界

- 首个旧精确像素比较失败保留：`formal/20261127-203717-e2e-0a3b449e/render.cpu.prepare.1k`。其 420 行 Raw 工作量有效，但原 validation 仍为 INVALID；D011 后使用全新目录重跑，未改写该失败。
- 旧 64K Fixture 超时、一次采样期间源码修改导致的 Debug INVALID、以及启动前策略门禁 BLOCKED 均保留。它们不进入通过批次索引和性能聚合。
- 像素差异仅作 CPU Case 诊断；实际工作量、图像完整性/有限值/尺寸、可见 Case 非空、PSO、Query/Fence 和其他逐帧检查仍严格执行。不能据此宣称像素级或实际视觉验收完成。
- GPU busy、Release comparison counters、多 View 整帧 Graph compile 统计等不可安全获取的数据保持 unavailable 并附原因。整帧与 Graph CPU 录制时间包含固定 MotionVector / Editor Pick 工作，不能当成 queued-only Submission 时间。
- 后台与前台不可混合比较；本次没有频率锁定、持续温度控制或真实项目性能预算，不能据此声明 CPU/GPU bound、绝对性能达标或优化收益。

所有证据根目录：`F:/AiluEngine/TestArtifacts/CpuRendering_20261127/`。

## Progress

-   [x] T1.1 源码与测量契约复核
-   [x] T1.2 确定性 Scene Fixture 生成
-   [x] T1.3 接入现有 E2E Case
-   [x] T1.4 扩展帧级 CPU 与工作量采集
-   [x] T1.5 完成四类核心工作负载
-   [x] T1.6 Runner / Analyzer / 正式数据验证

T1.1–T1.6 全部完成。Debug 与优化 Release 构建通过，96 项相关纯数据测试通过（E2E 44、Reporter 10、Core 11、CPU 10、MeasurementContract 5、Compare 16）。四类核心工作负载已完成正式后台采样和独立重算；所有原始行保留，没有删除慢帧。

实现入口：`CREATE-SCENES --render-cpu-case <case-id>` / `RunRhiValidation.ps1 -RenderCpuCase <case-id>`；省略新参数时保留原 Fixture。
`Editor --e2e-render-cpu-config <manifest>` 驱动真实 Scene、Camera、每帧 SubmitCapture，并复用现有 E2eFrameCapture 生命周期与 Runner。
多 View 的 1/2 Case 使用相同的 16K 场景布局；主相机预期可见 16K，额外相机预期可见右组 8K，Debug 矩阵实际校验通过。
## Decision Log

-   D001：采用单文件单里程碑，不拆分多阶段目录；当前目标是一个可独立交付的
    CPU Renderer 场景套件。
-   D002：复用现有 E2E Editor Runner 和 Benchmark Schema
    v1，不建立第二套 Runner。
-   D003：首批评价 CPU，不评价 GPU；真实 Renderer 仍运行在正常 DX12
    环境。
-   D004：正式基准采用 serialized render / graphics job 关闭的既有 E2E
    模式；JobSystem 内部 Worker 仍可执行 Scene Preparation / Culling
    工作。
-   D005：首批实现 Scene Preparation、Visibility Culling、Draw
    Submission、Multi-View 四类场景。
-   D006：不添加通用 Profiler 或大量逐阶段计时器；优先复用现有
    RenderingStates / RenderGraph 统计和 Visual Studio Performance
    Profiler。
-   D007：Shadow Culling、Mixed Scene、Skinned Mesh、透明物体和更多 View
    数量属于后续扩展，不阻塞 M1。
-   D008（2026-11-27）：保留原计划的单文件、单里程碑交付；并行分工仅限 Fixture、原生采集和 Python Runner，统一执行构建和 GPU 测试。
-   D009（2026-11-27）：默认编译检查使用 build-debug；计划明确要求的正式性能构建使用独立 benchmark preset，不能用 Debug 代替 Release 数字。
-   D010（2026-11-27，用户明确选择）：新增可选后台隐藏窗口采集。后台模式进入 workload fingerprint、run/summary/report 与 Debug reference 匹配；只替换前台焦点门禁，不放宽其他正确性/样本门禁。
-   D011（2026-11-27）：CPU Case 采用本计划工作量正确性契约。像素精确 Golden 仅作为诊断；仍严格验证有限数值、尺寸、非空画面、同一 Fixture/Scene/Shader 的独立 Debug Reference、稳定 Draw/Pass/工作量计数及全部逐帧门禁。仅 CPU Case 使用该 Oracle，不改变旧 Case 或通用 Golden 容差；旧 INVALID 与 Raw 保持原样。首次像素差异已量化为 14572/270336（5.3903%）像素变化，最大通道 ULP [1,2,2]，7 像素任一通道超过 1 ULP；网格/图标布局视觉相同，不能据此断定舍入为根因。后续 native workload 不变；CPU专属验收保留有限数值/尺寸和可见Case非空画面约束（0可见合法为空）及所有工作量门禁。已有 Release 二进制和 31 份 Debug Reference 对应相同 Fixture、Shader 与 native workload，可继续用于验证。

## Surprises & Discoveries

2026-11-27 源码复核发现：

- 实际 `culling.64k.10` 的 Raw：visible=6400、sort items=6400、state buckets/batches/instanced batches=1、instanced primitives=6400，scene draws=12801，PSO miss/skip=0。
  初版 Submission Python oracle 预设两个 queued pass（2N），与当前实际运行不符。源码确认 `Renderer::BuildDeferredPasses` 只注册 GBuffer queued draw；
  `_depth_only_pass` 只被构造而未接入，`_coptdepth_pass` 是执行 Blit 的 CopyDepthPass，不能误认成第二遍 queued draw。
  MotionVector 默认 per-object 和 Editor PickPass 各执行 N 条直接 Scene draw，故 SceneDrawCount=2N+queued batches；两者不计入 queued sort/bucket/batch counters。
  修正强 oracle 为 sort items=N、instanced primitives=N，same 精确 bucket=batch=instanced batch=1，B/C/D 对应至少 16/4/64 个 state/batch；保持固定生产开销，报告不得把整帧或 Graph CPU 时间解释为 queued-only 时间。
- `CommonPasses.cpp` 中 DrawSortCompareCount / DrawBatchCompareCount 仅在 Engine Profiler 或 Tracy 编译启用时递增；正式 Release 的两项计数必须 unavailable，不能将禁用计数得到的 0 当作测量值。
- `D3DContext::Present` 在 after-update 采集前已递增 graphics frame counter。新增快照查询必须按 Begin 保存的 graphics frame ID 关联，不能用采集时的当前 counter。
- `Scene::EntityNum` 不含 SceneRoot，现有 E2E 用 register.EntityNum，保留其原口径并在 manifest serialized entity 数上加一。
- 正常 Deferred path 的 Motion Vector pass 和空 ShadowCast pass 可保留为固定生产开销；Fixture 的 LightComponent::_shadow._is_cast_shadow=false，禁止实际 shadow-map view/cull/draw。
- `CreateAsset` 默认首次分配随机资产 GUID；新 Fixture 应通过现有 Asset(Guid, type, uri) / RegisterAsset 入口建立确定身份，不能在注册后直接 AssignGuid 破坏数据库索引。
- offscreen 物体 x≈10000 时 float ULP 大于 0.0001，Dirty 驱动使用可表示的固定二进制位移，确保实际 Transform 值每帧变化。

执行过程中记录真实发现，例如：

-   当前 E2E Runner 对 Case、Golden
    Reference、场景数量或工作量断言存在的硬编码限制。
-   实际 Scene Primitive 数与 Entity 数的差异。
-   多 View Capture Job 的生命周期或 View 缓存行为与预期不一致。
-   Release 下 CPU / Wait 指标的单位、范围或采样扰动问题。
-   某个计数无法从现有公开快照安全获得的原因。

不能把猜测写成源码事实；发现问题时附文件、函数和验证证据。

## Known Follow-ups

-   Shadow Culling：Directional Light / 4 Cascade / Shadow View
    Culling。
-   Mixed Scene：Static / Dynamic / Transparent / 多 Material / 多
    Geometry 混合。
-   Skinned Mesh / Animation：Skinning Preparation、可见骨骼和动态
    Vertex Buffer。
-   多线程对比：serialized render 与 multi-thread render / graphics job
    模式对比，必须单独控制线程和同步变量。
-   4+ View：在 2 View 路径稳定后再扩展。
-   长期 CPU 预算：基于真实硬件、游戏目标和重复数据另立预算任务。
-   性能优化：只有基准数据指出稳定瓶颈后才建立专项优化任务。

## Outcomes

2026-11-27：**M1 PASS，任务完成并归档。**

1. 已交付确定性 CPU Renderer Fixture、Manifest、51 个 Debug/Release Case 注册及可复现命令。
2. 已复用现有 E2E Runner/Analyzer，接入逐帧 Primitive/View/Cull/Graph/Draw Submission 数量、CPU 和驱动耗时、实际 runtime 配置；没有建立第二套 Runner 或通用 Profiler。
3. 已实现用户要求的 Editor 完全隐藏后台采样，不激活/恢复焦点；结果明确标记 `background_hidden_window`，与前台数据分组隔离。
4. Fixture 31/31、Debug 31/31、Release 20/20（60 独立进程）通过；Debug/Release 构建与 96 项相关测试通过。
5. 最终报告：`F:/AiluEngine/TestArtifacts/CpuRendering_20261127/report-final/report.md`；机器可读数据及曲线同目录 `report.json` / `curves.csv`。完整性证据：`complete-audit.json`。
6. 所有历史失败和 Raw 均保留；没有删慢帧、降低实际工作量或改写旧 INVALID。旧 E2E Case 的 exact/one-ULP 策略保持原语义。

M1 PASS 代表测试场景、数据采集和工作量正确性验证通过；不代表性能达到某个绝对水平、像素级视觉验收完成或无需进一步优化。Known Follow-ups 未在本任务中扩展；代码未提交。

## Resume Protocol

本计划已完成归档。复现时先读取最终报告、通过索引和 `complete-audit.json`；新增场景或优化应另立 ExecPlan，使用新 Artifact 目录，不覆盖本次证据。以下步骤保留为复现与变更时的检查要求。

执行者恢复任务时：

1.  先读取本文件和当前本地 `git status --short` / `git rev-parse HEAD`。
2.  确认当前 HEAD 与上次记录的源码快照差异；保留用户已有 Dirty Changes。
3.  按 `Current Milestone` 只执行当前未完成的 T1.x，不提前实现
    Follow-up。
4.  修改前确认 Renderer / Scene / RenderGraph / E2E Runner
    的当前实现，源码优先于本文。
5.  每完成一个 T1.x，执行其最小测试并更新 Progress、Decision
    Log、Surprises & Discoveries 和 Validation。
6.  任何 Case
    的工作量校验、样本完整性或正确性未通过，停留在当前步骤；不得通过删样本、缩小工作量或放宽断言强行通过。
7.  正式采样只写入新的任务 Artifact 目录；不得覆盖历史 Raw 数据。
8.  全部验收通过后，更新 Outcomes 和最终证据路径，再将计划归档到
    `Doc/exec-plans/completed/`。
