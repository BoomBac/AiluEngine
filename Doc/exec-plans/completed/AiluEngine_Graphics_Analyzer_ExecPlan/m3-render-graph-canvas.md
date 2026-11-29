# M3 — Read-only RenderGraph DAG Canvas

## Purpose

在 Graphics Analyzer 中加入可交互、只读的 RenderGraph 节点图，让用户能够从 Pass / Resource Dependency 角度理解一帧的实际渲染流程。

## Scope

- 新增 `RenderGraphCanvas`。
- Pass 节点展示编译后的 RenderGraph Pass。
- Edge 展示 Resource Version Dependency。
- 显示 Pass Type、编译顺序、输入输出资源和执行状态。
- 支持缩放、平移、Fit、MiniMap、搜索和过滤。
- 支持 Pass / Edge 选择及与 Events、Resources、Inspector、Texture Preview 联动。
- 支持多 View / 多 Graph Execution 切换。

## Non-goals

- 不创建、删除或编辑 Pass。
- 不修改连接或执行顺序。
- 不生成 RenderGraph 资产。
- 不重写 GraphCanvas / GraphDocument。
- 不实现复杂的通用自动布局编辑器。
- 不从 Pass Name 或 Resource Name 推断 Dependency。

## Architecture Constraints

### 1. Runtime DTO

Canvas 只读取 M1 生成的不可变 Snapshot。

推荐内部节点模型：

```cpp
struct RenderGraphCanvasNode
{
    u32 _pass_record_index = ~0u;
    u32 _sorted_index = ~0u;
    String _name;
    EPassType _type = EPassType::kGraphics;
    Vector<RenderGraphPassAccessSnapshot> _inputs;
    Vector<RenderGraphPassAccessSnapshot> _outputs;
};

struct RenderGraphCanvasEdge
{
    u32 _producer_pass_record_index = ~0u;
    u32 _consumer_pass_record_index = ~0u;
    RGHandle _resource_handle{};
    String _resource_name;
    EResourceUsage _usage = EResourceUsage::kNone;
};
```

最终结构可直接引用 Snapshot 数据，不必复制全部字符串和 Access。

### 2. Node / Edge Semantics

- 一个 Pass 对应一个 Node。
- 一个 Resource Version 的 Producer 到每个 Consumer 对应 Dependency Edge。
- 多个 Resource Version 连接同一对 Pass 时允许多条 Edge。
- Imported Resource 没有 Producer 时可显示为边界输入标记，不虚构 Producer Pass。
- 没有 Consumer 的输出可以在 Pass Node 上显示 Output Port / Final Output 标记。
- Buffer 与 Texture 都是 Dependency 来源；Texture Preview 仅对支持的 Texture Access 开放。

首版以 Pass-centric DAG 为主，不强制将每个资源都绘制成独立 Node，以避免节点数量膨胀。

### 3. Layout

使用确定性分层布局：

1. 使用编译依赖关系建立有向图。
2. 对无前驱 Pass 赋 Layer 0。
3. 按拓扑顺序计算 `layer = max(predecessor_layer + 1)`。
4. 同 Layer 按 `_sorted_index` 排序。
5. 节点位置按 Layer / Row 计算。
6. Edge 使用 Bezier 或现有 UIRenderer 曲线绘制。
7. 对同一 Pass 对之间的多条 Edge 做轻量偏移，保证可选中。

不引入大型自动布局库。若图中存在循环，说明 Capture / Compile 数据异常，应显示错误状态，不通过任意排序掩盖问题。

### 4. Interaction

允许：

- 点击 Node。
- 点击 Edge。
- Hover 显示资源和 Usage。
- Pan / Zoom / Fit。
- Search Pass / Resource。
- 按 Pass Type / Resource 过滤。
- 选择一个 View / Graph Execution。

禁止：

- 拖动 Node 改变实际布局数据。
- 创建 / 删除 Link。
- 创建 / 删除 Node。
- 保存 GraphAsset。
- 将编辑操作映射回 RenderGraph。

### 5. GraphCanvas Boundary

当前 GraphCanvas 使用 GraphDocument，并包含编辑行为。

M3 默认独立实现 `RenderGraphCanvas`，可复用：

- ScreenToGraph / GraphToScreen 的数学。
- Bezier Link Geometry。
- Grid / Scissor / MiniMap 的实现经验。
- UI Renderer 的绘制能力。

不得为复用 GraphCanvas 而引入 GraphDocument、GraphAsset 或 CommandStack。

## Baseline

M1 应已提供：

- Frame / View / Graph Execution Identity。
- Pass Record Index / Sorted Index。
- Resource Access。
- Dependency Edge。
- Event / Pass Mapping。

如果 M1 只有 Pass 列表和资源名称，没有可靠 Dependency Edge，M3 不得通过 UI 猜边，必须返回 M1 修复。

## Target Outcome

在 Graphics Analyzer 的 Graph Tab 中，用户可以：

- 一眼看到当前 View 的实际 Pass DAG。
- 看出 Graphics / Compute / Copy / RayTracing Pass。
- 看出资源版本如何连接 Producer / Consumer。
- 点击 Pass 定位 Event Tree 和 Inspector。
- 点击 Edge 定位资源及对应 Preview Access。
- 从某个输出资源追踪到下游消费者。

## Relevant Files

新增建议：

- `Editor/Inc/Diagnostics/GraphicsAnalyzer/RenderGraphCanvas.h`
- `Editor/Src/Diagnostics/GraphicsAnalyzer/RenderGraphCanvas.cpp`
- `Editor/Inc/Diagnostics/GraphicsAnalyzer/RenderGraphCanvasModel.h`
- `Editor/Src/Diagnostics/GraphicsAnalyzer/RenderGraphCanvasModel.cpp`

可能读取：

- `Editor/Inc/Graph/GraphCanvas.h`
- `Editor/Src/Graph/GraphCanvas.cpp`
- `Engine/Inc/Render/RenderGraph/RenderGraph.h`
- M1 的 Frame Graph Snapshot DTO
- M2 的 GraphicsAnalyzerWindow / Selection Context

不默认修改 GraphCanvas / GraphDocument。

## Milestones

M3 依赖 M2 工作台和 M1 Dependency Snapshot。

## Current Milestone

M3 — Read-only RenderGraph DAG Canvas。

## Implementation

### Step 1 — Build Canvas Model

1. 输入当前 View / Graph Execution 的 Snapshot。
2. 为每个 Pass 建立 Node。
3. 为每条 Dependency 建立 Edge。
4. 构建 `pass_record_index -> node_index` 映射。
5. 校验所有 Edge 两端都存在。
6. 校验 Resource Handle / Version 与 Snapshot 中 Access 一致。
7. 对异常数据返回明确错误，不生成部分虚假 DAG。

### Step 2 — Deterministic Layout

1. 计算拓扑 Layer。
2. 同层按 Sorted Index 排序。
3. 根据输入输出数量计算节点高度。
4. 计算节点矩形和 Edge 起止位置。
5. 处理多 Edge、长距离 Edge 和边界输入标记。
6. 支持 Fit / Pan / Zoom。
7. 只在 Snapshot 改变或布局尺寸改变时重新计算布局。

### Step 3 — Draw

1. 绘制 Grid / Background。
2. 绘制 Dependency Edge。
3. 绘制 Pass Node。
4. Node 内显示 Pass Name / Type / Index。
5. 显示 Inputs / Outputs 的数量和摘要。
6. 根据 Pass Type 使用稳定的视觉区分。
7. 选中 Node / Edge 高亮。
8. Hover 显示完整 Resource / Version / Usage 信息。

### Step 4 — Selection Link

- Node click -> `FrameAnalysisSelection` 选择 Pass。
- Edge click -> 选择 Resource Version / Access。
- Pass selection -> Event Tree 定位对应 Pass Event。
- Resource selection -> Resource Inspector。
- Texture Access selection -> Texture Preview。
- View / Execution 改变 -> 清空旧 Selection 并刷新 Snapshot。

### Step 5 — Filtering / Search

- 按 Pass Type 过滤。
- 按 Resource 名称过滤。
- 搜索 Pass。
- 高亮某 Resource 的所有 Producer / Consumer。
- 过滤后保留上下游上下文，或提供明确的“仅匹配节点”模式。
- 过滤不修改底层 Graph Snapshot。

## Progress

状态：`ACCEPTED / MEASURED_DRAW_LIMIT_RETAINED`。M2 已验收，2026-11-28 用户明确授权进入 M3。实际文件沿用 Editor/Widgets 目录。证据根 E3：F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-m3-01/。

## Decision Log

- D3.1：Node 是 Pass，Edge 是 Resource Version Dependency。
- D3.2：首版 Pass-centric，不强制所有 Resource 都变成 Node。
- D3.3：采用确定性拓扑分层布局，不引入大型自动布局依赖。
- D3.4：只读 Canvas 不复用 GraphDocument 作为数据模型。

## Surprises & Discoveries

记录多边、长边、分支、汇合、空 Graph、失败 Graph 和大量 Pass 的布局问题。

## Validation

### Controlled Graph Fixture

至少构造：

```text
Pass A -> Resource X v1 -> Pass C
Pass A -> Resource Y v1 -> Pass D
Pass B -> Resource Z v1 -> Pass C
Pass C -> Resource W v1 -> Pass D
Pass D -> Final Output
```

并覆盖：

- 多 Consumer。
- 同一 Pass Pair 多资源边。
- Imported Resource。
- 无 Consumer 的 Final Output。
- 同名 Pass。
- 同名 Resource。
- Buffer / Texture 混合依赖。
- Graphics / Compute / Copy Pass。
- 多 View / 多 Graph Execution。

### Acceptance

- [x] Node 数与编译 Pass 数一致。
- [x] Edge 数与编译依赖数一致。
- [x] 每条 Edge 的 Producer / Consumer / Resource Version 一致。
- [x] 无名称推断依赖。
- [x] 同名 Pass / Resource 不串联。
- [x] 点击 Node 正确定位 Event / Inspector。
- [x] 点击 Edge 正确定位 Resource / Preview access；Captured 像素留存仍属于 M4。
- [x] Pan / Zoom / Fit / Search / Filter 正常。
- [x] 不存在节点编辑、连线编辑和 GraphAsset 写入路径。
- [x] 大型 Graph 下 Canvas 绘制和布局成本有测量结果。

## Known Follow-ups

- 自动减少 Edge Crossings 的高级布局。
- Resource-centric Graph View。
- Queue / Async Compute Timeline。
- Graph Compare。
- Graph DOT 导出与离线分析由 S7 的既有能力优先承接，避免重复实现。

## Outcomes

实现完成并验收：独立只读 Canvas/Model 已接入 Graphics Analyzer Graph 页，Graph 与 Events/Resources 通过可调 SplitView 同屏联动。
新增文件沿用 Editor/Widgets 目录，未引入 GraphDocument/GraphAsset。CPU4495+168、最终完整Debug、独占私有原生和4096 Pass实际绘制测量完成。

- D3.5：Live DTO 不含 capture-only dependencies；Live 与截断 Capture 明确不可显示完整 DAG，不猜测缺边。
- D3.6：普通依赖选择精确 consumer input；WriteAfter ordering-only 选择 producer output。
- D3.7：Compile 按 consumer input record 顺序输出逐 access 依赖；相同 handle/range/usage 的重复 read 按同组 occurrence 匹配各自 access slot。
- D3.8：默认隐藏 internal-debugger 节点及关联边；搜索/类型/资源过滤只弱化非匹配上下文，不删除业务依赖。
- D3.9：Canvas 状态栏展示真实计数、视口和上一轮 paint CPU ms；仅在用户动作刷新诊断，不因计时自行循环失效缓存。

## Resume Protocol

M1 功能/数据层已通过，性能仍待验收；用户已明确授权 M3，M2 已验收。若 Edge 与编译结果不一致，回到数据源修复，不在 Canvas 中补丁猜边。

## Final validation and outcome

M3 ACCEPTED。E3/native-acceptance-report.md 为总表；E3/validation-result.json 保存完整源码hash与分层证据。
完整Debug04、CPU4495+168、native03七View/节点边选择/导航筛选/LightDark通过；实际截图已检查。
大型图Debug全图重绘中位102.657ms、局部9.700ms，仅为合成4096/4032真实Canvas paint测量，不是GPU/FPS或A/B认证。
私有性能overlay恢复、Main场景hash不变、所有宿主exit0、lease已释放；保持M1 PERFORMANCE_PENDING，M4未开始。
后续继续M4前重读README/progress/M4文件并核对工作区，不复用旧PID和输入坐标。
