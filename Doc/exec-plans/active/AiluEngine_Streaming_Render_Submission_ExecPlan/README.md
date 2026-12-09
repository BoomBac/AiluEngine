# AiluEngine — Streaming Render Submission ExecPlan

> 状态：M2 功能 PASSED；M3 功能/正确性已有 PASS，性能诊断 REGRESSION（同机冻结M1对照，Debug与Develop分别验证），整体未放行；M4 NOT STARTED · 2026-12-07
> M3 隔离工作区：`F:\AiluEngine\Worktrees\streaming-render-m3`，基线 `c1d7e972`；已三方合入含 VFX 的主干 `974fa4a2`，保留双方内容。本轮三项审查问题及 Stop 恢复缺陷已修复，最终 `build-debug-final` PASS；验收索引为 `F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_M3_20261205_fix01/acceptance-summary.json`，历史失败及证据边界见 progress。
> 落库路径：`Doc/exec-plans/active/AiluEngine_Streaming_Render_Submission_ExecPlan/`
> 最新历史对照：`F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_Historical_20261206_01/RESULT.md`；18进程/5400样本，4K/Empty/16K P50分别退化46.64%/82.08%/12.99%。此前同一当前binary的内部开关A/B不代表整体无回退，且其idle误标实际为Baseline3D，已更正。细节、旧程序身份与限制见 progress。
> 最新Develop对照与VS：`F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_Develop_VS_20261207_01/RESULT.md`；有效18进程/5400帧，4K/Empty/16K P50退化60.13%/186.85%/14.87%。两侧30秒VS、私有PDB及校正调用栈完成；当前Gizmo SetData→ApplySync→CreateResourceSync有真实资源创建/驱动分配，精确等待份额仍未测量。本轮未改性能实现，M4未开始。
> 执行顺序：按 M0 → M1 → M2 → M3 → M4 顺序执行，当前阶段通过后才进入下一阶段。

> 最新修复（2026-12-07，用户授权直接修改）：Gizmo 世界线/屏幕线/纹理四边形采用 UI 式 dynamic UPLOAD、关闭 vertex bindless SRV、按安全 frame-slot 和帧内 Submit 分组复用。Debug/Develop 构建、原生几何 normal/GBV、同帧双提交隔离通过；实际 native allocation 稳定。对修复前 c0d8d5d8 的 Develop 18进程/5400帧对照，4K P50 27.5233→19.6768ms（-28.51%）、Empty 3.9623→1.3448ms（-66.06%），16K -4.34% 为 NO_CLEAR_CHANGE。屏幕轴图像为 PASS_WITH_TEMPORAL_BASELINE，非逐像素相等。证据 `F:/AiluEngine/TestArtifacts/GizmoDynamicGeometry_20261207_01/RESULT.md`；未重新证明整版达到 M1/M3 全部门槛，M4 未开始。此前“未修改性能实现”仅描述前序诊断。

> 后续修复与诊断（2026-12-07）：ResourceMgr驻留维护已改为事件/deadline驱动，保留预算与显式驱逐的完整路径；限定验收见 `F:/AiluEngine/TestArtifacts/ResourceResidency_20261207_01/RESULT.md`。六轮受控Debug完成帧对照确认DynamicMotion +3.16ms、PickBuffer +2.91ms；真实阶段计时定位共有封包/geometry捕获，persistent upload owner扫描未命中，调度负对照只使PickBuffer下降约0.44ms。阶段总成本不等于各项净增量，详见 `F:/AiluEngine/TestArtifacts/PassRemainder_20261207_01/RESULT.md` 与 progress。临时计时代码已精确恢复，默认Debug恢复构建通过，M3整体仍未放行。

> P2剩余归因（2026-12-07）：同DLL开关六轮确认两Pass几何阶段均约节约0.87–0.88ms，无缓存冲突/版本回退。真正M1源码复原与当前缓存版再做六轮匹配诊断，draw/绑定/变体计数一致；插桩总Pass均值增量DynamicMotion+2.514ms、PickBuffer+2.016ms，分布于构造、几何、材质及追加阶段。IsReady仅解释约0.10–0.11ms。匹配VS两侧各30秒/900完成样本、精确PDB和栈审计通过，看到新增owner构造与geometry owner vector的Debug迭代器成本；材质余项和未改查找阶段的增量机制仍未因果隔离。详见[m3-regression-attribution.md](m3-regression-attribution.md)与`F:/AiluEngine/TestArtifacts/GeometryRegressionAttribution_20261207_01/RESULT.md`。生产源码已恢复，CPU/GPU时段已归还，不替代P1真实收益或M3性能验收。

> P3合批/缓存（2026-12-07）限定验收通过：Pick只合并原顺序相邻兼容项，DynamicMotion复用原queued实例提交；MotionVector pass/刚体与CPU_DEFORM variant结果有界缓存。Debug构建、原生cache/batch/errors0、24份DDS精确数值与六进程1800完成帧通过。DynamicMotion P50 20.09575→2.72490ms（-86.44%）、PickBuffer7.20910→5.36520ms（-25.58%），SceneDraw8064→2944、primitive覆盖不变；初版Pick全排序127像素ID变化已拒收，最终保序版本整数ID精确匹配。详见[m3-scene-pass-batching.md](m3-scene-pass-batching.md)及`F:/AiluEngine/TestArtifacts/ScenePassBatching_20261207_01/RESULT.md`。这是Debug Profiler ON局部组合收益，不替代Develop/Release或全M3验收；M3仍PARTIAL、M4未开始，轻量封包仍暂缓。

## Purpose

> 2026-12-07 快照缓存已获授权迁入生产，轻量封包暂缓。Debug构建/两CPU smoke/normal与GBV版本安全门禁通过；真实六轮同条件A/B中PickBuffer P50 7.9260→7.2310ms（-8.77%，IMPROVEMENT），DynamicMotion 20.39475→20.0360ms（-1.76%，NO_CLEAR_CHANGE），draw计数不变。见[m3-geometry-snapshot-cache.md](m3-geometry-snapshot-cache.md)；[P0原型](m3-draw-capture-prototype.md)保留历史局部结果。M3仍PARTIAL，M4未开始。

将现有整帧式 CPU 渲染命令生产、录制与提交，改造成同一帧内流式生产、并行原生录制、有序提前提交的流水线；同时纠正 `GpuCommandWorker`、`CommandGroup` 等通用调度设施位于 DX12 后端的架构问题。

最终以真实 Tracy / PIX 证据证明流水线重叠与收益，不以线程数量、队列非空或编译成功代替性能与正确性验收。

## Scope

- 上移调度器、命令组、提交元数据、CPU 批次形成、Job 调度、顺序与完成协议至通用 Render 层。
- 统一 `RunAsync` / `RunSync` 核心调度；支持动态批次及已完成连续前缀的提交。
- 建立 Registry 并发新增发布、静止期退休，以及共享数据所有权、Frame Begin / Seal / Complete 协议。
- 保持现有 Graphics Jobs、RHIQueue、Barrier、CommandBufferPool、FrameResource、单 Graphics Queue；完成 A/B 性能对照与收敛。

## Non-goals

- 不新增独立 RHIThread、不实现多 CPU 渲染帧同时在途，不移除下一帧渲染前的 `WaitForRender`。
- 不引入 Async Compute / Copy Queue、多队列 RenderGraph、GPU scheduler、GPU allocator 重构或 RenderGraph aliasing 改造。
- 不全面重写 JobSystem、CommandBuffer、GfxCommand、PSO、资源系统；不拆分 ResourceUpload 为新子系统。
- 不新增 CPU/GPU Timeline 面板；使用现有 Tracy / PIX 与统计快照。暂不改变现有 BackBuffer 数、VSync、FrameSlot 数及 Present 节流策略。
- 不为尚未存在的第二后端制造大量虚接口、通用插件系统或模拟 Metal/Vulkan 后端。

## Architecture Constraints

### A. 最终层次（必须落实，不是目录搬迁）

```text
Application / EngineRuntime
    └─ graphics runtime lifecycle / frame coordination
RenderPipeline / RenderGraph / resource producers
    └─ GraphicsContext common frontend API
        └─ Render::GpuCommandWorker (upper-layer owner)
            ├─ CommandGroup / SubmitParams (backend-neutral)
            ├─ ordered ingress / frame protocol
            ├─ recording batch scheduler + JobSystem
            └─ GraphicsContext / RHICommandBuffer / RHIQueue contracts
                └─ DX12: decode GfxCommand, native recording, descriptor ownership,
                         queue-state resolve, ExecuteCommandLists, native Present / Fence
```

优先选择 `GraphicsContext` 的通用实现层作为 Worker 唯一 owner（`Scope<GpuCommandWorker>`；在 `GraphicsContext.cpp` 由现有图形运行时生命周期初始化/销毁，使用不完整类型时将析构定义放在 cpp）。这是本计划的设计决策，不是既有事实。不要让 D3DContext 创建、持有、启动或停止 Worker，也不要由 RenderPipeline 持有：资源创建、UI-only、无窗口/offscreen、初始化和测试不总依赖 RenderPipeline。若启动顺序确需改为由 EngineRuntime 显式持有，则记录决策与理由，仍保持唯一 owner，不添加第二全局单例。

- 目标文件优先仅新增 `Engine/Inc/Render/GpuCommandWorker.h`、`Engine/Src/Render/GpuCommandWorker.cpp`（CommandGroup、SubmitParams、RecordingBatch 放在此或已有合适头内）；必要的共用 GraphicsContext API 放回原文件。无必要不拆成多个 scheduler/helper 子模块。
- 通用调度代码及其头文件不得直接 include DX12/D3D12 头、使用 `D3DContext`/`D3DCommandBuffer` downcast、持有 `DescriptorRecording` 或操作 `D3DDescriptorMgr`；后端必须自行处理本地录制资源和 native 生命周期。允许已有 GraphicsContext.cpp 的 backend factory 保留 DX12 选择；不借本任务清扫所有历史 RHI 泄漏。
- 公共 `GraphicsContext::ExecuteCommandBuffer` / mode / terminal 入口尽量复用；公共帧/队列编排非虚或薄接口，后端仅暴露必要的录制、原生提交、终端操作与取消 hook。不要为每个 GfxCommand 引入一次额外虚派发。
- `Render::GpuCommandWorker` 决定 CPU 命令顺序、录制/派发/何时提交；DX12 决定如何将命令转成 Native CommandList、如何同步 GPU 及如何释放 GPU 对象。跨 backend 契约不得要求 D3D12 类型。
- `GpuResourceRegistry` 的 Handle / Generation、Submission Fence、FrameSlot Fence、Swapchain Fence 语义保持独立。禁止为减少 CPU 等待而用 CPU mutex 代替 GPU barrier/fence。

### B. 不变量

1. 单一 ingress 全序：命令序号与入队必须为同一线性化操作；多 producer 不允许先取序号、后乱序入队。序号使用 u64 单调计数或显式 `(frame, index)`，不能在并发 producer 活跃时 reset。捕获记录如仍需帧内 u32 序号，在消费/归帧时导出并验证溢出。
2. 所有 Job 录制完成顺序可以不同；Native 提交只能按队首连续成功前缀。Upload / 外部同步 / 特殊回调 / Present 的真实语义不得改变。明确哪些操作必须串行录制，哪些必须隔离提交；GPU 顺序不等于 CPU 侧资源变更顺序。
3. CommandGroup 在发布后由 worker 独占（或 Job 独占），包含的命令、捕获元数据、引用与 lease 在消费前有效；命令组移动、取消、提交、析构只转移或释放一次所有权。
4. 新增资源先发布，再允许依赖它的组进入录制；已发布 slot 不在读者存活时修改 generation 或销毁。Wrapper 可见、native ready、GPU ready 分开处理。
5. `FrameComplete` 仅表示 CPU 已完成录制、提交和约定清理；不表示 GPU 完成。所有帧内存/资源回收必须继续使用正确的实际提交 Fence，禁止提前记录预计 fence 代替真实提交值。
6. 新帧前端仍需等上一帧后端完成才切换 `_active_slot` / reset FrameAllocator。下一帧逻辑更新可按现状重叠。禁止未经验证的跨帧前端并发。
7. CPU/GPU 工作均采用有界调度；不以任意大队列、无限增配 allocator/list 或持续轮询换取图表好看。不得持队列锁执行 Job、等 Fence、运行回调或执行资源析构。
8. Stop / resize / mode switch / shutdown 均遵守 stop accepting → drain/cancel → join → GPU 退休；已提交前缀不能回滚，失败必须明确标记、保留 native owner 到真实 fence/显式 shutdown，不能假装成功 Present。

## Baseline

本计划最初基于 GitHub `BoomBac/AiluEngine` 的 master (`34fc58931e60c8319943f78ff38a4d0e016ff35b`) 拟定，已于 M0 基于本地实际主干提交 `0737b9e2` 核对并修正。当前证据：

| 源码事实 | 对本计划的影响 |
|---|---|
| `D3DContext.h` 66–159：DX12 namespace 下定义 SubmitParams、GpuCommandWorker、嵌套 CommandGroup，拥有 `_descriptor_preparation` 与后端取消逻辑 | 不可机械搬文件；先拆分后端专属所有权 |
| `D3DContext.cpp` 307–312：Push 使用 atomic index + ParallelQueue + 独立 CV | 序号与队列顺序存在 MPSC 风险；独立 CV 可能丢唤醒 |
| `D3DContext.cpp` 516–687：先 WaitForMain，再 Sync Registry，普通组堆积至 upload / end 后最多分 6 批，join 全部后提交 | M1 优化批次；M3 提前开始消费 |
| `D3DContext.cpp` 824–887：RunSync 与 RunAsync 划分/派发逻辑不同 | 合并调度核心，保留不同 owner/驱动方式 |
| `D3DContext.cpp` 1384–1416、1975–2008、2677–2711：Execute / Present / EndFrame / CreateResource 入口在 DX12，Immediate 可直提 | 迁移所有入口、初始化与特殊路径 |
| `D3DGraphicsServices.cpp` 通过 `_context._cmd_worker` 排 Shader 更新；`GraphicsContext.cpp` 创建各 pool，退出先 stop worker / wait GPU | 移除 D3D owner、保持 shader 边界与初始化/清理依赖 |
| `GpuResource.cpp` Resolve 使用 `_published_slots`，Sync 可 resize `_slots` 并退休；`GpuResource.h` 注明无 reader 的安全点 | M2 不能直接在前端或后端运行整套 Sync |
| `RenderGraph.cpp` 964–1120、`FrameCaptureTypes.h` 18–25：`CapturePassMetadata` 已改用 `Ref<const RenderGraphDebugSnapshot>` 持有所有权快照 | M2 仅需保护 `FrameCaptureWriter`/session 并发与序号归属，不再存在悬空图指针 |
| `Application.cpp` 1123–1154：PresentFrame 先于 `_after_update_delegate` 和 NotifyRender；`RenderPipeline.cpp` 138–156 等上一帧并切换槽 | Present 不能等同 Seal；帧前资源命令与帧后回调需要协议 |
| `RenderingStates.h` `RenderData/Reset/DisplayData`；前端 RG 也写 RenderData | 并行时分离累计并安全发布 |
| `RenderConstants::kFrameCount = 2`，FrameResource slot = 3；D3DQueue 按真实列表顺序补状态 barrier | 复用，无需改 GPU 同步机制 |

用户提供的 Tracy 截图（Frame 1555 约 44.44 ms）显示 `WaitForRender`、`WaitForMain` 和 `WaitForGPU` 明显；没有 GPU 执行轨道，截图不能证明 GPU 利用率或真实收益。本计划不将截图近似值作为性能基线。

### Preflight（在 M1 开始时完成，不新增独立里程碑）

冻结当前 commit/dirty 状态，保存配置；确认 Windows/设备/驱动/分辨率、VSync、Graphics Jobs、CPU 与 GPU workload、Tracy/PIX 开关和采样方法。至少选定一 CPU-bound、一 GPU-bound、一小场景、一高 DrawCall 场景（可共用现有 benchmark fixture）；尽量固定 camera、seed、内容、分辨率。用现有基准命令预热并保存基线帧统计、首入队/首录制/首提交、wait zones、native lists/submits、内存峰值，保留基线可执行文件或复现 commit，避免每阶段重建旧版本。若缺少指标，只添加最小 zone/counter；不重做性能系统。基线缺 GPU 证据记录为未验证。

## Target Outcome

```text
Frame N: Prepare/Begin
Main:      produce A ─── produce B ─── produce C ─── Seal ── Logic N+1
Render:        record A ─── submit A ─── record B/C ── drain/Present/Complete
GPU:                         execute A ────────── execute B/C ────────────
Main N+1:  WaitForRender (仅等待剩余后端工作) → NewFrame/Prepare
```

- 通用 Worker 和 Group 可在不包含 DX12 头的翻译单元中构建；RHI backend 仅保留 native 操作。
- 同一帧存在真实前端与后端录制重叠；至少一个合法 GPU submit 发生在同一帧 Seal 前（受控测试必须证明）。
- 有序提交、资源/descriptor/帧槽安全、正常启停、Editor/Player/Offscreen/单线程行为均通过验收。
- 基线与最终结果可重复比较；如果收益不足，明确归因并收敛，不盲目叠加优化。

## Relevant Files

| 区域 | 文件（以 checkout 为准） |
|---|---|
| 通用调度目标 | `Engine/Inc/Render/GpuCommandWorker.h`（拟新增）, `Engine/Src/Render/GpuCommandWorker.cpp`（拟新增） |
| 入口及生命周期 | `Engine/Inc/Render/GraphicsContext.h`, `Engine/Src/Render/GraphicsContext.cpp`, `Engine/Src/Framework/Common/EngineRuntime.cpp`, `Engine/Src/Framework/Common/Application.cpp`, `Engine/Src/Render/RenderPipeline.cpp` |
| 当前实现及 native 边界 | `Engine/Inc/RHI/DX12/D3DContext.h`, `Engine/Src/RHI/DX12/D3DContext.cpp`, `Engine/Src/RHI/DX12/D3DQueue.cpp`, `Engine/Src/RHI/DX12/D3DCommandBuffer.cpp`, `Engine/Src/RHI/DX12/D3DGraphicsServices.cpp`, `Engine/Inc/RHI/DX12/DescriptorManager.h`, `Engine/Src/RHI/DX12/DescriptorManager.cpp` |
| 命令/Jobs | `Engine/Inc/Render/GfxCommand.h`, `Engine/Src/Render/GfxCommand.cpp`, `Engine/Inc/Render/CommandBuffer.h`, `Engine/Src/Render/CommandBuffer.cpp`, `Engine/Inc/Framework/Common/Container.hpp`, `Engine/Inc/Framework/Common/JobSystem.h`, `Engine/Src/Framework/Common/JobSystem.cpp` |
| 资源/调试 | `Engine/Inc/Render/GpuResource.h`, `Engine/Src/Render/GpuResource.cpp`, `Engine/Src/Render/FrameResource.cpp`, `Engine/Src/Render/RenderGraph/RenderGraph.cpp`, `Engine/Inc/Render/RenderingStates.h`, `Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`, `Engine/Src/Render/FrameDebugger/FrameCaptureService.cpp` |
| 已有回归 | `Test/RhiValidation.cpp`, `Test/RhiCommandPacketValidation.h`, `Test/RhiDescriptorWorkerValidation.h`, `Test/RhiStateOverlayValidation.h`, `Test/RhiSubmissionStress.h`, `Test/RenderWorkerRestartRegression.py` |
| 项目规则 | `AGENTS.md`, `Doc/architecture/index.md`, `Doc/architecture/threading.md`, `Doc/architecture/rhi-dx12.md`, `.agents/skills/ailu-render-frame-validation/SKILL.md` |

## Milestone Overview

| Milestone | 内容 | 独立验收门禁 |
|---|---|---|
| [M0](m0-baseline-and-audit.md) | 主干冻结、流式性能指标填充、既有门禁与 M1 前 5 项边界审计（跳过重型基线量化） | 静态头边界、Debug 构建、RHI 回归、指标填充及 M1 契约定稿 |
| [M1](m1-scheduler-and-layering.md) | Worker/Group 上移，统一调度，动态批次，连续就绪提交 | 层次边界、顺序/取消、有界性、首提交延迟；保留 WaitForMain |
| [M2](m2-publication-and-concurrency.md) | Registry 新增发布、资源版本、捕获、统计、Immediate 并发安全 | 受控并发注册、更新、销毁正确；尚不启用完整流式消费 |
| [M3](m3-streaming-frame-protocol.md) | Begin / Seal / Complete，实际同帧 streaming | 真实同帧重叠及 Seal 前 submit；生命周期/模式/窗口路径正确 |
| [M4](m4-tuning-and-convergence.md) | 4 场景 A/B、批次参数、背压/峰值、移除重复路径 | 关键性能无明显回退、证据完整、架构收敛 |

## Global Rules / Validation

- 遵循 AGENTS.md：普通变量 snake_case、成员 `_snake_case`、静态 `s` 前缀、常量 `kCamelCase`、类型/函数 PascalCase；新增代码目标 160 列；不顺手格式化其他代码。
- 每阶段先做最小测试，再执行必要的 `cmake --build --preset build-debug`。避免每个小步骤都全量 build；不使用 build-develop。真实 GPU 正确性测试在 Debug/GBV 或现有验证配置进行，性能测量使用相同构建和开关、关闭 GBV 干扰。若性能仅限 Debug，明确限定结论。
- 测试产物写 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_<run_id>\mX\...`，每次使用新路径；记录 commit、命令、配置、原始证据路径与结果。测试 case 使用 `Test/RhiValidation.cpp` 已支持的名称；若新增测试需登记，不捏造命令结果。
- 涉及画面及帧稳定性时遵循 `.agents/skills/ailu-render-frame-validation/SKILL.md`。编译、GPU 无报错、数值/图像、Tracy/PIX 证据分别报告。
- 当前阶段验收未通过不得继续；禁止通过 sleep、禁用验证、吞异常、跳过 draw、强制 WaitForGpu、改场景或降低渲染质量掩盖错误。
- M1–M4 期间允许临时 A/B 配置，但一套 scheduler 核心，禁止长期维持两套复杂调度器。临时 toggle 不允许热切到半帧；在静止期应用，M4 收敛后清理。
- 不执行与用户未要求的 git push/merge/破坏性清理。若发现 unrelated 改动，不覆盖；在 progress 记录。

## Known Follow-ups

- 跨帧前端/后端并行、进一步移除或移动 WaitForRender；显式每帧 Context、CPU-only/GPU-visible 帧内存解耦。
- Swapchain Fence / Present/VSync 节流专项审计；ResourceUpload 创建/数据复制解耦；Async Compute 与 RenderGraph 多队列。
- 根据 M4 的真实关键路径决定是否立项，不纳入本计划的完成定义。

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Outcomes

见 [progress.md](progress.md)；此文件是唯一动态任务状态来源。续跑前的 CPU 基线协议与结果见 [baseline-cpu.md](baseline-cpu.md)。

## Resume Protocol

1. 阅读本 README、progress.md、当前 milestone 文件；只按该阶段需要读取相关架构文档和源文件，不读取整个任务包或全部 Doc。
2. 核对 HEAD、working tree、前阶段验收证据；续跑前确认未完成变更，不重做已通过步骤。
3. 按当前 milestone 的顺序完成任务，记录设计偏离、新发现、阻塞、验证命令/结果及 next step；每个阶段更新 progress，证据不足标 NOT RUN / BLOCKED。
4. 当前阶段所有强制 Acceptance Criteria 通过后才标 PASSED 并推进。若新发现迫使扩大 Scope，先记录和界定最小修复，不默默进入后续任务。
5. M4 完成后更新长期架构文档，写 Outcomes，保留可回溯证据。按仓库约定归档，由用户或授权执行者决定是否合并。
