# M1 — Unified Capture Identity & RenderGraph Snapshot

## Purpose

建立 Graphics Analyzer 唯一、不可变、可跨 View 关联的 Frame Capture 数据模型。

M1 只处理数据，不做新的 Editor 工作台和 Graph Canvas。

## Scope

- 为 Capture 明确 FrameIndex 和 CaptureRevision。
- 将一个 Frame 内各 View / Graph Execution 的 RenderGraph Snapshot 与 Capture 关联。
- 保存 Pass 稳定身份、排序信息和 Event 映射。
- 保存 Resource Handle / Version / Access / Physical Texture Description。
- 保存编译后的 Resource Dependency Edge。
- 保证最终 Capture 只包含 Value Data，不保留 Graph / Pass / Resource 裸指针。
- 确保 Capture 未启用时快速路径不产生额外分配和锁竞争。

## Non-goals

- 不修改 FrameDebuggerWindow UI。
- 不修改 RenderGraphTextureWindow UI。
- 不实现 Graph Canvas。
- 不捕获纹理像素。
- 不新增 GPU Timestamp。
- 不重构 FrameCaptureWriter 的通用存储策略，除非测试证明当前结构无法安全承载数据且已获批准。

## Architecture Constraints

### 1. Capture Model

优先在现有 `FrameCapture` 上扩展，而不是创建第二套 Frame Capture Service。

候选结构：

```cpp
struct FrameGraphPassIdentity
{
    u64 _view_id = 0u;
    u64 _graph_execution_id = 0u;
    u32 _pass_record_index = ~0u;
    u32 _sorted_index = ~0u;
};

struct FrameGraphDependencyCapture
{
    FrameGraphPassIdentity _producer;
    FrameGraphPassIdentity _consumer;
    u32 _resource_id = 0u;
    u32 _resource_version = 0u;
};

struct FrameGraphViewCapture
{
    u64 _view_id = 0u;
    u64 _graph_execution_id = 0u;
    String _camera_name;
    Vector<RenderGraphPassSnapshot> _passes;
    Vector<RenderGraphTextureSnapshot> _textures;
    Vector<FrameGraphDependencyCapture> _dependencies;
};
```

这不是要求逐字照抄的最终 API。实施前应检查已有 Snapshot DTO，能复用就不复制。

### 2. Stable Identity

Pass Identity：

```text
capture_revision
+ frame_index
+ view_id
+ graph_execution_id
+ pass_record_index
```

`sorted_index` 用于展示和排序，不作为 Pass 唯一身份。

Resource Identity：

```text
capture_revision
+ frame_index
+ view_id
+ graph_execution_id
+ RGHandle(id, version)
```

Event Identity：

```text
capture_revision + event_id
```

不要使用资源名称、Pass 名称、对象指针或 vector 当前顺序作为跨 Capture 身份。

### 3. Dependency Edge

依赖必须来自编译时的真实 Producer / Consumer 关系。

- 一个 Resource Version 的 Producer 到每个 Consumer 都有一条逻辑依赖。
- 同一 Pass 对之间允许存在多条不同 Resource Dependency。
- Imported Resource 的初始版本可以没有 Producer。
- 最终输出可以没有 Consumer。
- Edge 必须保留 Resource Handle / Version。
- 不要仅按 Pass 顺序连接相邻节点。

### 4. Threading / Lifetime

- RenderGraph 执行线程可以产生 Value Snapshot。
- Capture Worker 可以继续写各自 Writer Chunk。
- Graph Snapshot 进入 Session 的操作必须有明确线程同步。
- FinalizeFrame 只能在所有 Writer 完成后合并。
- 不允许在 FrameCapture 内保留 `RenderGraph*`、`CompiledRenderPass*`、`RenderPass*` 或 transient resource pointer。
- 不允许 UI 遍历活动中的 RenderGraph。

### 5. S7 Contract

所有公共 Schema 修改必须遵循 M0 的唯一 owner 决策。不得为了让 Graphics Analyzer 快速运行，私自更改 S7 只读文件或在 S7 目录外创建第二套不兼容的 Capture Schema。

## Baseline

当前已存在：

- `FrameEvent` 和 `RenderGraphPassCapture`。
- `RenderGraphResourceAccessCapture` 保存 Handle ID / Version / Usage / Subresource。
- `RenderGraphDebugSnapshot` 保存 FrameIndex / ViewId / ExecutionId / Pass Access / Texture Metadata。
- `CapturePassMetadata` 通过 CommandBuffer 将当前 Compiled Pass 传给 D3DContext。
- FrameCaptureFinalizer 合并并 remap Writer Chunk 的 Event / Payload / String / Object 索引。

当前缺口：

- FrameCapture 无完整 Frame / View / Graph Execution 身份。
- Pass Capture 没有完整 View / Graph Execution Identity。
- Snapshot 没有显式 Dependency Edge。
- Capture 最终结果没有 per-view Graph Snapshot 历史。

## Target Outcome

对一次 Frame Capture，能够完整回答：

- 捕获的是哪个 Frame？
- 这个 Frame 执行了哪些 View？
- 每个 View 执行了哪个 Graph？
- 每个 Graph 有哪些 Pass？
- Pass 的编译顺序和记录顺序是什么？
- Pass 的输入输出资源版本是什么？
- 哪些 Pass 之间存在真实 Resource Dependency？
- 哪个 Frame Event 对应哪个 Graph Pass？

## Relevant Files

- `Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`
- `Engine/Inc/Render/FrameDebugger/FrameCapture.h`
- `Engine/Inc/Render/FrameDebugger/FrameCaptureSession.h`
- `Engine/Inc/Render/FrameDebugger/FrameCaptureWriter.h`
- `Engine/Src/Render/FrameDebugger/FrameCaptureService.cpp`
- `Engine/Src/Render/FrameDebugger/FrameCaptureFinalizer.cpp`
- `Engine/Src/Render/FrameDebugger/FrameCaptureSession.cpp`
- `Engine/Src/Render/FrameDebugger/FrameCaptureWriter.cpp`
- `Engine/Inc/Render/RenderGraph/RenderGraph.h`
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`
- `Engine/Src/RHI/DX12/D3DContext.cpp`
- `Test/RenderCaptureAcceptance.h`
- `Test/RhiRenderGraphValidation.h`

具体文件以当前 checkout 为准；M0 未批准的文件仍不可写。

## Milestones

M1 必须先于 M2～M4。M1 未 PASS 不允许开始 UI 数据联动。

## Current Milestone

M1 — Unified Capture Identity & RenderGraph Snapshot。

## Implementation

### Step 1 — Capture Frame Metadata

1. 在 Capture 生命周期开始时确定唯一 `frame_index`。
2. Capture Finalize 时保存 `capture_revision`。
3. 保证 Capture Metadata 与实际写入该 Session 的 Frame 对应。
4. Capture 被取消或截断时仍能准确报告来源 Frame 和不完整状态。

### Step 2 — View / Graph Execution Snapshot

1. 在 RenderGraph Execute 已完成 Compile / PrepareResources 后构建当前 Graph Value Snapshot。
2. 保存当前 View Identity、Graph Execution Identity、Camera 信息和执行状态。
3. 仅在 Frame Capture Active 时把 Snapshot 交给 Capture Session。
4. 一个 Frame 可追加多个 View Snapshot，不得按 ViewId 覆盖同 Frame 的先前 Graph Execution。
5. 同一 View 如果在同一 Frame 中执行多个 Graph，必须保留各自 Execution。

### Step 3 — Explicit Dependency Data

1. 在编译后的 Pass / ResourceVersion 数据上生成 Dependency Edge。
2. 用当前 Graph 内的 Pass Record Index 作为端点。
3. Edge 保存资源 Handle / Version。
4. 同一 Producer / Consumer 之间不同资源的边不能合并丢失。
5. 若 Compile 失败，保留 Graph Failure 状态，不伪造空 DAG 成功结果。

### Step 4 — Pass Event Mapping

1. 在 `CapturePassMetadata` 中传递当前 Graph Execution 的标量身份。
2. 在 D3DContext 记录 Pass Capture 时写入对应身份。
3. 利用 FrameEvent 的 Pass Payload 与 Pass Capture Index 建立 Event 映射。
4. 验证多 View 中同名 Pass 不串联。
5. 验证并行 CommandGroup 录制时 Event ID / Pass Identity 稳定。

### Step 5 — Finalization

1. Session 合并 Graph Snapshot Value Data。
2. Writer Chunk 继续执行现有 remap。
3. 最终 FrameCapture 不保留任何 transient pointer。
4. 统一检查 Capture CPU Memory Budget 和截断状态。
5. Capture 完成后 UI 只读不可变数据。

### Step 6 — Capture-Off Fast Path

在 `AILU_ENABLE_FRAME_DEBUGGER` 开启但未请求 Capture 时验证：

- 不构造 Graph Capture 字符串。
- 不复制完整 Pass / Resource Snapshot。
- 不创建 Capture Writer。
- 不为新数据增加全局锁。
- 不为每帧增加无界内存分配。

## Progress

2026-11-28：M0 PASS。M1 数据实现、Debug/native 功能验收及整套宏关闭 build/link 均通过。匹配配置 Capture-off A/B 被外部 GPU 占用阻止，用户要求本轮保留待验收、停在 M1；总 Gate 为 PERFORMANCE_PENDING，详见 progress.md。

## Decision Log

- D1.1：Capture Graph Snapshot 使用 Value Data。
- D1.2：一个 Frame 的多个 View / Graph Execution 必须完整保留。
- D1.3：Dependency Edge 在 Engine 编译数据边界生成，不由 Editor 猜测。

## Surprises & Discoveries

记录 Session Finalize 时序、Graph 多 View 实际执行模式、并行录制下的身份冲突和 Snapshot 成本。

## Validation

### Unit / Contract

- [x] FrameIndex 与 CaptureRevision 一致。
- [x] 同一 Frame 多 View 不覆盖。
- [x] 同一 View 多 Graph Execution 不覆盖。
- [x] 同名 Pass 不发生身份冲突。
- [x] 同名 Resource 不发生身份冲突。
- [x] Producer / Consumer Edge 与受控 Graph 的预期完全一致。
- [x] 多 Consumer、多个 Resource Version 和 Imported Resource 均正确。
- [x] Event ID / Pass Capture 映射完整。
- [x] Capture Finalize 后没有 Graph / Pass / Resource 裸指针。
- [x] Capture 截断和失败状态正确。

### Integration

- [x] `AILU_ENABLE_FRAME_DEBUGGER=0` 完整默认 ALL 及 RhiValidation target 编译/链接均 exit 0（不运行 OFF 捕获 case）。
- [x] Debug Editor 构建通过（build-debug-04，exit 0）。
- [x] 现有 CMD-WORKER / RG-CONTRACT 通过（native-02，均 exit 0）。
- [x] M4最终集成补验：匹配配置ABBAABBA八轮strict PASS，Debug串行50-pass用例时间与进程peak memory中位数无正向差；详见progress.md的M4最终证据。
  仅关闭该测量范围的性能待验收，不扩大为Release/并行、GPU busy time、post-warmup分配或全Engine无泄漏结论。

### Acceptance Criteria

M1 必须证明一次多 View Capture 能准确保存 Graph / Pass / Resource / Event 的关联。仅通过编译或单 View 截图不算通过。

## Known Follow-ups

- 本阶段不保存 Texture 像素。
- GPU Timestamp 和 Resource Physical Aliasing 数据不在本阶段添加。
- 如 Capture Schema 被 S7 使用，必须完成兼容策略和版本记录。

## Outcomes

M1 已实现 frame/execution/pass 稳定身份、immutable graph retention、真实 dependency 和 Barrier 事件；三种录制模式 oracle 全通过。性能未采样，用户要求本轮停在 M1；总 Gate 及未覆盖项见 progress.md，M2–M4 未实施。

## Resume Protocol

先确认 M0 PASS 和当前共享文件授权，再从最近未通过的 Capture Identity / Dependency / Event Mapping 验收恢复。
