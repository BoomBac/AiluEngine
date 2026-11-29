# M0 — Source Audit & Integration Gate

## Purpose

在修改任何产品代码之前，确认 Graphics Analyzer 的数据来源、对象所有权、Capture 生命周期、线程边界、S7 任务边界和准确的文件修改范围。

M0 是强制 Gate。它不是简单的接口草图；必须以当前 checkout 的源码和活动任务为依据。

## Scope

1. 核实当前 checkout、工作区、分支和构建隔离。
2. 核实 FrameCapture 的请求、BeginFrame、录制、FinalizeFrame 和 LatestCapture 生命周期。
3. 核实 RenderGraph 的 Record / Compile / Execute / EndFrame 顺序及多 View 行为。
4. 核实 FrameCapture RG Pass Event 与 RenderGraph Snapshot 的关联能力。
5. 确定统一数据身份、Selection Context 和 Graph Dependency 数据来源。
6. 明确 S7-diagnostics 与本任务的职责边界、数据契约和共享文件所有权。
7. 产出每个后续 Milestone 的精确 Write Allowlist。

## Non-goals

- 不修改 Engine / Editor 产品代码。
- 不修改 FrameCapture Schema。
- 不修改 RenderGraph / Renderer / RHI。
- 不重写 FrameDebuggerWindow 或 RenderGraphTextureWindow。
- 不创建新的 Manager、Singleton 或线程框架。
- 不提前实现 GraphCanvas。

## Architecture Constraints

### A. 必须追踪的真实生命周期

核实并记录以下调用链：

```text
FrameCaptureService::RequestCapture
    ↓
FrameCaptureService::BeginFrame
    ↓
FrameCaptureService::ActiveSession
    ↓
RenderGraph::Execute
    ├── Compile / PrepareResources
    ├── RenderGraphDebugSnapshot
    ├── CapturePassMetadata
    └── CommandBuffer submission
          ↓
       D3DContext / GpuCommandWorker
          ├── RecordRenderGraphPassCapture
          ├── Draw / Dispatch / Barrier capture
          └── FrameCaptureWriter chunks
    ↓
FrameCaptureService::FinalizeFrame
    ↓
FrameCaptureFinalizer
    ↓
FrameCaptureService::LatestCapture
```

必须确认：

- `FinalizeFrame()` 发生时所有 Capture Writer 是否已经停止写入。
- RenderGraph / CompiledRenderPass 指针在 command recording worker 解析时是否仍有效。
- 多 View 的 Graph Execution 是否发生在同一个 Frame Capture Session。
- 同一个 Renderer Graph 中 `_execution_id`、`_view_id`、`_frame_index` 的语义。
- Graph EndFrame / transient pool release 与 Capture Finalize 的先后关系。
- Capture 被取消、截断、资源未就绪或 Graph Compile 失败时的状态。

最终 `FrameCapture` 不得保存 RenderGraph、RenderPass、CompiledRenderPass、ResourceNode、CommandBuffer 或源 Texture 裸指针。

### B. 统一身份候选

M0 需要确认以下身份是否足够，以及是否存在重复/重置风险：

```text
Frame:
    capture_revision
    frame_index

View:
    view_id
    source_camera_id
    scene_identity
    array_slice

Graph:
    graph_execution_id

Pass:
    pass_record_index
    sorted_index
    name_ordinal

Resource:
    RGHandle(id, version)

Event:
    capture_revision + event_id

Access:
    pass identity + access_index + is_output
```

Resource Name、Pass Name、Camera Name 只能用于展示和辅助搜索，不得独立用于跨对象匹配。

### C. Dependency Source of Truth

当前 `RenderGraph::Compile()` 根据 ResourceVersion 的 Producer / Consumers 构建依赖。

M0 必须确认：

- 一个 Resource Version 的 Producer / Consumers 是否足以还原 DAG。
- 同一 Producer / Consumer 之间存在多个 Resource Dependency 时如何表达。
- Imported Resource 没有本 Graph Producer 时如何显示。
- 没有 Consumer 的最终输出如何显示。
- Buffer 和 Texture 是否都进入 Pass Access Snapshot。
- Pass Record Index 与 Sorted Index 的稳定范围。

优先在 Engine 编译边界产生明确的 Dependency Value Snapshot；Editor 不得按名称或显示顺序推断依赖。

### D. S7 Integration Gate

当前 S7-diagnostics 已有独立的 Frame Capture / RenderGraph Viewer 计划。

M0 必须阅读：

- `Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/PARALLEL_PROTOCOL.md`
- `Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/S7-diagnostics/README.md`
- `S7-diagnostics/m0-adapters.md`
- `S7-diagnostics/m2-capture.md`
- `S7-diagnostics/m4-delivery.md`
- S7 `progress.md`

明确以下职责：

| 内容 | 归属建议 |
|---|---|
| 离线 Benchmark / Capture 数据分析、HTML / CLI | S7 |
| 原生 Editor Frame / View / Pass 导航 | Graphics Analyzer |
| Live GPU Texture Preview | 现有 Renderer / RenderGraphTextureDebugger |
| Captured Texture Preview | Graphics Analyzer 的 Capture-time 扩展 |
| FrameCapture 公共 Schema | 由维护者指定唯一 owner |
| 公共 Editor Dock / Menu 注册 | 集成者独占 |

不得同时让 S7 和 Graphics Analyzer 修改 FrameCapture Schema 或现有窗口。

**没有明确批准共享文件修改时，M0 不得将后续阶段标记为可实施。**

如果当前数据契约不足，写出 `integration-request.md`，内容包括精确文件、最小字段、调用方向、生命周期、线程影响、测试、回滚和 S7 影响。

### E. GraphCanvas 决策

源码确认当前 GraphCanvas：

- 依赖 GraphDocument。
- GraphDocument 具有 Asset、Apply、Revert、CommandStack 等编辑语义。
- GraphCanvas 支持节点拖动、连线拖动、选择和评论。

因此默认采用新的只读 `RenderGraphCanvas`。M0 不允许通过构造临时 GraphAsset / GraphDocument 来绕过这一约束。

## Baseline

- GitHub 源码阅读参考：`34fc58931e60c8319943f78ff38a4d0e016ff35b`。
- S7 文档参考：`61d80838f855df2d6ed6da53bbc3cde12963ea79`。
- 本地真实 SHA、Branch、Dirty State 必须在 M0 开始时填写。
- M0 先执行 `git status --short`、`git diff --name-only`、`git ls-files --others --exclude-standard`。
- 检查根 `AGENTS.md`、现有 active ExecPlan 和当前 build preset。

## Target Outcome

M0 交付以下文档结果：

1. 当前 checkout 基线记录。
2. FrameCapture / RenderGraph / Renderer 的真实生命周期图。
3. Frame / View / Graph / Pass / Resource / Event 身份定义。
4. Capture Session 与 Graph Snapshot 合并策略。
5. S7 与 Graphics Analyzer 的职责边界及维护者决策。
6. 后续 M1～M4 的精确文件 Write Allowlist。
7. 受控测试场景和验收 Oracle。
8. 若有共享接口缺口，提交 `integration-request.md`。

## Relevant Files

- `Engine/Src/Render/FrameDebugger/FrameCaptureService.cpp`
- `Engine/Src/Render/FrameDebugger/FrameCaptureFinalizer.cpp`
- `Engine/Inc/Render/FrameDebugger/FrameCaptureSession.h`
- `Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`
- `Engine/Inc/Render/FrameDebugger/FrameCapture.h`
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`
- `Engine/Inc/Render/RenderGraph/RenderGraph.h`
- `Engine/Src/RHI/DX12/D3DContext.cpp`
- `Engine/Inc/Render/Renderer.h`
- `Engine/Src/Render/Renderer.cpp`
- `Engine/Src/Render/RenderGraph/RenderGraphTextureDebugger.cpp`
- `Editor/Src/Widgets/FrameDebuggerWindow.cpp`
- `Editor/Src/Widgets/RenderGraphTextureWindow.cpp`
- `Editor/Src/Graph/GraphCanvas.cpp`
- `Engine/Inc/Graph/GraphDocument.h`
- S7 README / progress / M0 / M2 / M4 / Parallel Protocol

## Milestones

M0 是整个 ExecPlan 的前置 Gate。M1～M4 仅在 M0 PASS 后执行。

## Current Milestone

M0 — Source Audit & Integration Gate。

## Implementation

### Step 1 — 建立隔离工作区

1. 从维护者指定的共同基线创建 `ai/graphics-analyzer` worktree。
2. 建议位置：`F:\\AiluEngineWorktrees\\graphics-analyzer`。
3. 检查 CMake preset 是否指向共享 build directory。
4. 检查 Editor Project / AssetDB / DDC / layout / log / pipe / session 输出是否隔离。
5. 检查磁盘空间和 GPU / Editor 独占预约。
6. 不在主工作树启动多个实现 Agent。

### Step 2 — 追踪 FrameCapture

读取 `FrameCaptureService.cpp`、`FrameCaptureSession.h`、`FrameCaptureFinalizer.cpp` 和 `D3DContext.cpp`。

输出：

- Capture Request 到 Ready 的时序。
- Session / Writer 的线程归属。
- Writer Chunk 合并和 Event ID remap。
- Capture 取消与 Finalize 的安全条件。
- FrameIndex 和 CaptureRevision 的实际来源。

### Step 3 — 追踪 RenderGraph

读取 `RenderGraph::Execute()`、`Compile()`、`EndFrame()` 和 Renderer 的 RenderView 调度。

输出：

- 每个 View 的 Graph Execution 数量。
- `view_id`、`execution_id`、`frame_index` 的生成位置。
- Pass Record Index、Sorted Index 的含义。
- Texture / Buffer Resource Access 的 Snapshot 覆盖范围。
- Dependency Producer / Consumer 的准确构建规则。
- Transient 资源何时回收或复用。

### Step 4 — 设计 Capture Graph DTO

只在文档中确定候选模型，不在 M0 实现：

```cpp
struct FrameGraphDependencySnapshot
{
    u32 _producer_pass_record_index = ~0u;
    u32 _consumer_pass_record_index = ~0u;
    RGHandle _resource_handle{};
};

struct FrameGraphViewSnapshot
{
    u64 _view_id = 0u;
    u64 _graph_execution_id = 0u;
    u64 _frame_index = 0u;
    Vector<RenderGraphPassSnapshot> _passes;
    Vector<RenderGraphTextureSnapshot> _textures;
    Vector<FrameGraphDependencySnapshot> _dependencies;
};
```

以上只是候选形状，最终应优先复用已有 `RenderGraphDebugSnapshot` 和 `FrameCapture` 类型，避免复制字段。

必须确定 Graph Snapshot 是：

- 在 Capture Session 内按 View 保存 Value Snapshot；或
- 通过单独 Capture Sidecar 与 `capture_revision` 关联。

不能仅在 Editor 读取 Renderer 的“最新 Snapshot”，因为它可能已经不是被捕获的 Frame。

### Step 5 — 设计 Event / Pass 关联

确认 `FrameEvent` 的 `kRenderGraphPass` payload 与 `RenderGraphPassCapture` 的索引关系。

关联必须能区分：

- 同名 Pass。
- 多 View 中同名 Pass。
- 同一 Graph 中重复 Pass 名。
- 多个 Graph Execution。
- 多 CommandGroup 并行录制。

建议由 Pass Capture 显式携带稳定 Pass Identity；不能依赖 UI 遍历顺序。

### Step 6 — S7 协调和文件审批

记录：

- S7 是否继续拥有离线 Capture Viewer。
- Graphics Analyzer 是否拥有原生 Editor UI。
- Capture 公共 Schema 的唯一修改 owner。
- 需要修改的 Engine / Editor / Test 文件。
- 哪些共享修改由集成者执行。
- 是否允许在 S7 任务之外修改 FrameCapture / RenderGraph 核心。

未批准的文件保持只读。

### Step 7 — 固定 Acceptance Fixture

至少定义一个受控场景：

- 两个 View 使用相同 Pass 名称。
- 两个 Graph Execution 处于同一个 Frame。
- 两个 Resource 使用相同显示名称但不同 Handle。
- 一个 Resource Version 有多个 Consumers。
- 一个 Imported Resource 无本 Graph Producer。
- 一个最终输出没有 Consumer。
- 一个 Pass 同时有 Texture 和 Buffer Access。
- 一个 Draw / Dispatch 位于目标 Pass 内。
- 至少一个 Barrier。

记录期望节点数、依赖边数、Pass Event 映射和 Resource Identity。

## Progress

M0：PASS（2026-11-28）。审计、当前用户主干授权、共享 Schema 唯一 owner、精确写域与 fixture 见 `m0-audit.md`。

## Decision Log

- D0.1：M0 不修改产品代码，只建立数据与集成契约。
- D0.2：如果 S7 与本任务对共享文件的所有权未达成一致，保持 BLOCKED。
- D0.3：GraphCanvas 不直接绑定 GraphDocument 运行时数据。

## Surprises & Discoveries

记录源码与旧文档不一致、线程时序、数据缺口和身份冲突。

## Validation

- [x] 实际 checkout SHA / branch / worktree 已记录。
- [x] `git status --short` 和未跟踪文件已审计。
- [x] FrameCapture 生命周期有源码调用链证据。
- [x] RenderGraph 多 View / Graph Execution 生命周期有源码证据。
- [x] Capture Writer 在 Finalize 前停止写入的条件已确认。
- [x] Frame / View / Graph / Pass / Resource 身份已定义。
- [x] Dependency Edge 的数据来源已确认。
- [x] S7 职责和 Schema Owner 已明确。
- [x] 后续 Milestone Write Allowlist 已获得维护者批准。
- [x] 受控 fixture 的期望结果已固定。

### Acceptance Criteria

M0 只有在以上必需检查全部通过且共享文件所有权明确后才能 PASS。

如果维护者尚未批准 FrameCapture / RenderGraph / Editor 共享文件修改，M0 状态必须是 `BLOCKED`，不能以“先做 UI”绕过。

## Known Follow-ups

- 如 S7 需要读取新的 Graph DTO，使用版本化只读接口或文件格式交接。
- 任何 FrameCapture Schema 变化必须有唯一 owner 和迁移策略。
- 测试入口若需修改共享 `Test/CMakeLists.txt`，交集成者处理。

## Outcomes

已完成 M0 审计。当前用户要求在 master 实施，替代建议 worktree；详细证据见 `m0-audit.md`，唯一状态见 `progress.md`。

## Resume Protocol

先检查 M0 的 Blocker 和最新 S7 状态，再继续数据契约确认。不要在 M0 未 PASS 时开始 M1。
