# AiluEngine Graphics Analyzer — ExecPlan

> 状态：`COMPLETED / M4_ACCEPTED / M1_PERFORMANCE_ACCEPTED_SCOPED_DEBUG`
> 计划类型：跨 Engine / Renderer / Editor 的大型工程
> 归档目录：`Doc/exec-plans/completed/AiluEngine_Graphics_Analyzer_ExecPlan/`

## Purpose

将现有 `FrameDebuggerWindow`、`RenderGraphTextureWindow` 和 RenderGraph 调试数据整合为一个原生 Editor 工具：

**Graphics Analyzer — GPU Frame Capture & RenderGraph Inspector**

以一次 Frame Capture 为中心，统一浏览：

- Frame / View / RenderGraph Execution。
- RenderGraph Pass DAG。
- Draw / Dispatch / Barrier 等执行事件。
- Texture / Buffer 等资源访问关系。
- Pass 输入输出及 Before / After 纹理结果。
- Pipeline State、Geometry、Resource Binding 和诊断信息。

最终目标是让用户从一帧的渲染结果出发，能够追踪到产生该结果的 Pass、资源版本、Draw/Dispatch 和资源状态变化。

## Scope

1. 统一 Frame Capture 与 RenderGraph 调试数据的身份和关联。
2. 将现有 Frame Debugger 与 RenderGraph Texture Preview 的主要交互迁移到同一个 DockWindow。
3. 新增只读 RenderGraph DAG Canvas。
4. 建立统一 Selection Context，使 Pass、Event、Resource、Dependency 和 Texture Preview 相互联动。
5. 支持捕获帧的纹理结果留存；Live Preview 与 Captured Preview 明确分离。
6. 在数据源可靠的前提下展示 GPU 时间和 RenderGraph Resource Lifetime。

## Non-goals

- 不实现完整 GPU Command Replay。
- 不实现 Draw / Dispatch 单步重放。
- 不实现 Shader 单步调试。
- 不把 RenderGraph 变成可编辑 GraphAsset。
- 不重写 RenderGraph 调度、资源池、RHI 或 Renderer 架构。
- 不默认捕获所有 Pass 的全分辨率输出。
- 不为 UI 便利引入新的全局 Manager、Singleton 或线程框架。
- 不复制 S7 离线 Diagnostics Dashboard 的报告、历史分析和导出能力。

## Architecture Constraints

### 1. Engine 与 Editor 的职责

Engine 继续负责：

- FrameCapture 生命周期和不可变 Capture 数据。
- RenderGraph 编译结果、Pass / Resource Access / Dependency 元数据。
- Live Preview 的 GPU 观察 Pass。
- Captured Preview 的捕获时机、GPU 同步和资源生命周期。

Editor 负责：

- Graphics Analyzer 窗口、布局、筛选和选择状态。
- Graph Canvas 的只读展示。
- Inspector、事件树、资源列表和纹理预览 UI。
- 不保存跨帧有效的 RenderPass、CompiledRenderPass、ResourceNode 或 transient Texture 裸指针。

禁止 Engine 依赖 Editor。

### 2. 稳定身份

名称只用于显示，不得作为跨 View、跨 Graph 或跨 Frame 的唯一身份。

至少区分：

```text
Capture:
    capture_revision
    frame_index

View:
    view_id

Graph execution:
    graph_execution_id

Pass:
    pass_record_index
    sorted_index

Resource:
    RGHandle(id, version)

Event:
    capture-local event_id

Texture observation:
    access_index
    is_output
    mip_level
    array_slice
    request_generation
```

完整身份应由所属 Frame / View / Graph Execution 与局部 ID 组合构成。

### 3. Capture 与 Snapshot

当前 `FrameCapture` 和 `RenderGraphDebugSnapshot` 是两套数据：

- FrameCapture 保存 Event、Draw、Dispatch、Barrier、RG Pass 和 Resource Access。
- RenderGraphDebugSnapshot 保存 frame/view/execution 信息、Pass Access 和 Texture 元数据。
- M1 已提供跨 View/execution 的稳定关联契约和共享值 Snapshot；本段原有缺口详见 Baseline。

M1 必须先解决该问题，再做 UI 联动。禁止在 Editor 侧用 Pass 名称或资源名称猜测对应关系。

### 4. RenderGraph DAG

Graph Canvas 展示的是**实际编译后的 DAG**，不是 Pass 声明顺序，也不是 Graph 编辑器。

- Node：RenderGraph Pass。
- Edge：Resource Version Dependency。
- Edge 至少标注资源名、Handle Version 和 Usage。
- Dependency 必须来自 RenderGraph 编译时的 Producer / Consumer 关系。
- 不得通过资源名称相同推断依赖。
- 不得将 Debugger 自己插入的 Preview Pass 混入普通业务 DAG；内部调试事件应有明确标识和显示策略。

### 5. GraphCanvas 复用边界

当前 `Editor/Graph/GraphCanvas` 依赖 `GraphDocument`，并包含节点拖动、连线编辑、评论和 GraphAsset 语义。

不得构造虚假的 GraphAsset / GraphDocument 来承载运行时 RenderGraph。

优先新增轻量只读 `RenderGraphCanvas`。可以参考或复用 GraphCanvas 的坐标变换、曲线、缩放和平移实现，但不要求改造通用 Graph 编辑器。

### 6. Preview 与 Resource Lifetime

必须区分：

- **Live Preview**：当前运行中的 RenderGraph，使用现有 `RenderGraphTextureDebugger`。
- **Captured Preview**：在目标 Frame 执行期间复制并保存的图像结果。

RenderGraph Transient Texture 在 Graph / Frame 生命周期结束后可能被资源池复用。历史 Capture 不得在之后重新 Resolve 原始 transient handle 并冒充历史图像。

GPU 复制、状态转换、Subresource 和 Fence 必须进入现有 Graph / RHI 生命周期协议。不得为了预览强制等待 GPU idle。

### 7. 性能约束

- 非 Capture 状态不分配 Capture 专用内存、不生成调试字符串、不遍历完整事件数据。
- Graphics Analyzer 窗口隐藏时停止不必要的 Preview / Thumbnail 请求。
- 默认只捕获 Metadata。
- Thumbnail / Full Output History 必须显式开启并受预算限制。
- 不允许每帧为所有资源无条件增加 GPU Copy。
- 所有性能判断必须有 A/B 数据，不预设未经测量的开销承诺。

### 8. S7 并行任务边界

仓库已有 `AiluEngine_AI_Peripheral_Sprint/S7-diagnostics`：

- S7 M2 已计划 Frame Capture / RenderGraph Viewer。
- S7 M4 已计划可选独立 Editor Panel。
- S7 当前 Write Allowlist 不允许直接修改 Engine 核心、FrameCapture Schema、RHI / RenderGraph / PSO 和现有 FrameDebugger / TextureWindow。
- S7 的定位是离线诊断数据消费；本计划定位是原生 Editor 实时工作台。

M0 必须与 S7 维护者明确数据契约和功能边界。未获得共享文件修改许可前，不得修改 S7 明确保护的文件，也不得通过新文件绕过公共接口审批。

## Baseline

### 源码参考

本计划编写时通过 GitHub 读取的源码搜索结果指向：

`34fc58931e60c8319943f78ff38a4d0e016ff35b`

该 SHA 仅作为文档阅读参考，不代表执行 Agent 的本地 checkout。M0 必须记录实际：

- `git rev-parse HEAD`
- branch / worktree
- `git status --short`
- 当前 active ExecPlan 和未提交文件
- 实际 build preset 与输出目录

S7 README 中记录的参考 SHA 为 `61d80838f855df2d6ed6da53bbc3cde12963ea79`，与本次读取的源码参考 SHA 不同。M0 必须确认差异，不得假设两个任务基于相同 checkout。

### 已有能力

| 模块 | 当前状态 |
|---|---|
| FrameCapture | 有 Event / Draw / Dispatch / Barrier / RG Pass / Resource Access |
| FrameCaptureService | 支持请求捕获下一帧、BeginFrame、FinalizeFrame、LatestCapture |
| RenderGraphDebugSnapshot | 有 FrameIndex、ViewId、ExecutionId、Pass Access 和 Texture 元数据 |
| RenderGraphTextureDebugger | 有选中纹理 Preview、Pass Before/After、Thumbnail、Freeze 等请求路径 |
| Renderer | 持有 RenderGraphTextureDebugger，并提供 Editor-facing forwarding API |
| FrameDebuggerWindow | 有 Event Tree、Filters、Pipeline State、Geometry、Binding 和 Statistics |
| RenderGraphTextureWindow | 有 Texture List、Pass Access Sequence、Preview、Mip/Slice、显示模式和 Thumbnail |
| GraphCanvas | 是 GraphDocument / GraphAsset 编辑器，不是运行时只读 Graph Viewer |

### 已确认的缺口

1. `FrameCapture` 本身没有完整的 Frame / View / Graph Execution 身份。
2. `CapturePassMetadata` 当前主要传递 RenderGraph / CompiledRenderPass 临时指针；最终 Capture 不能保留这些指针。
3. `RenderGraphDebugSnapshot` 当前没有显式 Dependency Edge。
4. RenderGraph Snapshot 主要保存每个 View 的最近执行结果，不是完整 Capture 历史。
5. FrameCapture 与 RenderGraph Snapshot 之间没有完整多 View 关联。
6. `FrameCaptureOptions` 已定义 MetadataOnly / OutputThumbnails / FullOutputHistory，但现有 FrameDebugger UI 请求使用 MetadataOnly；必须核实输出模式实际实现，不得把枚举定义当成功能。
7. 当前 Texture Preview 依赖当前 Graph 执行时插入 GPU 观察 Pass；它不能自动恢复已经结束的 Transient Texture。
8. GraphCanvas 直接依赖 GraphDocument，不能直接作为运行时 Graph 数据容器。

## Target Outcome

交付一个原生 DockWindow：`Graphics Analyzer`。

用户可以：

1. 请求捕获下一完整帧。
2. 在捕获结果中选择 View。
3. 查看该 View 的 RenderGraph DAG。
4. 选择 Pass 并查看输入、输出和对应执行事件。
5. 选择 Resource / Dependency 并查看其访问路径。
6. 选择纹理访问边界并查看 Live 或 Captured Preview。
7. 查看 Draw / Dispatch 的 Pipeline State、Geometry、Binding 和 Barrier。
8. 在数据可靠时查看 GPU 时间与逻辑 Resource Lifetime。

原有两个窗口的主要功能不得在迁移中丢失。底层 `FrameCaptureService` 和 `RenderGraphTextureDebugger` 不因 UI 合并而被强行合并为一个 Engine 类。

## Relevant Files

### Engine — Frame Capture

- `Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`
- `Engine/Inc/Render/FrameDebugger/FrameCapture.h`
- `Engine/Inc/Render/FrameDebugger/FrameCaptureService.h`
- `Engine/Inc/Render/FrameDebugger/FrameCaptureSession.h`
- `Engine/Inc/Render/FrameDebugger/FrameCaptureWriter.h`
- `Engine/Src/Render/FrameDebugger/FrameCaptureService.cpp`
- `Engine/Src/Render/FrameDebugger/FrameCaptureFinalizer.cpp`
- `Engine/Src/RHI/DX12/D3DContext.cpp`

### Engine — RenderGraph / Renderer

- `Engine/Inc/Render/RenderGraph/RenderGraph.h`
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`
- `Engine/Inc/Render/Renderer.h`
- `Engine/Src/Render/Renderer.cpp`
- `Engine/Inc/Render/RenderGraph/DebugTexturePreviewTypes.h`
- `Engine/Inc/Render/RenderGraph/RenderGraphTextureDebugger.h`
- `Engine/Src/Render/RenderGraph/RenderGraphTextureDebugger.cpp`
- `Doc/architecture/render-graph.md`
- `Doc/architecture/rendering.md`

### Editor — Existing Windows

- `Editor/Inc/Widgets/FrameDebuggerWindow.h`
- `Editor/Src/Widgets/FrameDebuggerWindow.cpp`
- `Editor/Inc/Widgets/RenderGraphTextureWindow.h`
- `Editor/Src/Widgets/RenderGraphTextureWindow.cpp`
- `Editor/Inc/Editors/TexturePreviewWidget.h`
- `Editor/Src/Editors/TexturePreviewWidget.cpp`
- `Editor/Src/Widgets/EditorLayer.cpp`

### Editor — Graph / UI

- `Editor/Inc/Graph/GraphCanvas.h`
- `Editor/Src/Graph/GraphCanvas.cpp`
- `Engine/Inc/Graph/GraphDocument.h`
- `Engine/Inc/Graph/GraphAsset.h`
- `Editor/Inc/Dock/DockWindow.h`
- `Editor` DockManager / Menu registration
- UI `SplitView` / `UITableElement` / `TreeView` / `Image` / `ScrollView`

### Tests

- `Test/RhiValidation.cpp`
- `Test/RhiRenderGraphValidation.h`
- `Test/RenderCaptureAcceptance.h`
- `Test/RenderCaptureAcceptance.cpp`（若当前 checkout 存在，以源码为准）
- `Test/CMakeLists.txt`（共享注册文件，需集成者批准）
- 现有 Editor Automation / Dock / RenderGraph capture 测试入口

## Milestones

| Milestone | 目标 | Gate |
|---|---|---|
| M0 | 源码基线、数据契约、S7 边界与写权限确认 | 决策和文件所有权明确 |
| M1 | 统一 Frame / View / Graph / Pass / Resource Capture 数据 | 多 View 身份与依赖正确 |
| M2 | Graphics Analyzer 原生工作台与旧窗口功能迁移 | 原功能无回归、共享选择联动 |
| M3 | 只读 RenderGraph DAG Canvas | DAG 与编译结果逐边一致 |
| M4 | Captured Texture Preview、资源生命周期和最终集成 | 历史图像正确、预算与生命周期安全 |

## Current Milestone

M4 — Captured Texture Preview & Final Validation，已验收。M0–M4完成，M1性能待验收由最终匹配配置A/B关闭（限Debug串行Capture-off用例）。
实现、分层证据、已知限制和历史失败见progress.md与m4文件；没有commit/push。

## Progress

唯一状态入口为 `progress.md`。每个 Milestone 通过后记录：

- 实际 checkout SHA。
- 修改文件。
- commit。
- 构建命令和退出码。
- 测试 case 与 oracle。
- Editor / GPU / 人工交互验收证据。
- 未通过项和后续风险。

## Decision Log

- D000：采用独立 Graphics Analyzer 工作台；底层 FrameCapture 和 TextureDebugger 保持职责独立。
- D001：Graph Canvas 是只读运行时视图，不复用 GraphDocument 作为运行时数据模型。
- D002：Frame / View / Graph Execution / Pass / Resource 必须有稳定复合身份；资源名不作为唯一键。
- D003：M0 必须处理 S7-diagnostics 的范围重叠和共享文件所有权；没有明确批准不得修改受保护文件。

## Surprises & Discoveries

- FrameCapture 已经有 RG Pass / Resource Access 记录，因此无需再造第二套 Draw / Dispatch Capture。
- RenderGraph Snapshot 已经有所有 Pass Access 的 Value Snapshot，但没有显式 Dependency Edge。
- GraphCanvas 的编辑语义比 RenderGraph Viewer 所需能力更广，不适合直接套用。
- S7 已有 Frame Capture / RenderGraph Viewer 计划，必须避免重复建设和共享文件冲突。

## Validation

- M0：源码调用链审计、数据模型一致性检查、工作区和活动任务冲突检查。
- M1：多 View / 多 Graph Execution / 重名 Pass / 重名 Resource / Resource Version / Parallel Recording 验证。
- M2：FrameDebugger 原有事件与 Inspector 回归、Texture Preview 回归、Light/Dark 交互。
- M3：受控 DAG 的节点和依赖边逐项比对。
- M4：Transient 资源复用后历史图像仍正确；GPU budget、取消、截断、Fence 和窗口关闭验证。

任何没有实际运行的检查标记 `NOT_RUN`，不得标 PASS。

## Known Follow-ups

- GPU Timestamp 若没有可映射到 Pass 的可靠数据源，先标记 unavailable，不在本任务中擅自重写 RHI Query。
- Buffer 内容查看、Shader 调试、完整 GPU Replay 不属于本计划。
- S7 离线 Dashboard 的数据格式和 Graphics Analyzer 的在线 UI 需要通过明确的只读数据契约交接。
- 历史 Capture 数量和保留策略不在首版默认范围内；首版至少保证一个已完成 Capture 的生命周期正确。
- 历史像素目前支持single-sample 2D/array的已实现UNORM/float格式；packed color、压缩格式、MSAA、3D与packed depth-stencil明确Unsupported。
- 逻辑GPU preview预算是上传payload，非物理显存/peak staging计量；Thumbnail仍需读取完整选中mip。
- M3的大型Canvas全图重绘与MiniMap遍历成本保持已测量限制，本轮不扩展LOD优化。

### S7 / native capture maintenance

S7继续消费原有JSON v1 metadata与DOT；Graphics Analyzer的历史像素是Engine内存API，不把slot/callback/pixel vector加入v1序列化。
`FrameCapture::CapturedImages()`可在metadata Ready后仍有Pending；消费者须检查每个slot状态和完整Capture/Frame/View/Execution/Pass/Access/Handle/Mip/Slice身份。
无像素结果不能通过未来frame重新Resolve历史transient handle补齐。背景sink只发布CPU值，Editor纹理上传留在main/UI thread。
修改共享FrameCapture头后，保留S7原四源文件standalone编译/导出/loader/DOT回归；新增链接依赖或schema变化须另行协商。

## Outcomes

M4 ACCEPTED：显式历史thumbnail/full、精确Before/After、独立CPU像素、预算/取消/fence retirement、逻辑Lifetime及原生UI已交付。
CPU416+168+4495、主干完整Debug/私有产品构建、GPU344checks/43images/1352texels、三个既有native回归、S7 v1和双主题UI通过。
固定ABBAABBA共8run全部strict PASS；50-pass Debug串行Capture-off p50 A15.37820ms/B14.99295ms，未观察到正向时间或进程内存峰值中位数回归。
此测量不认证Release/并行性能、GPU busy time或post-warmup分配/全Engine无泄漏；M3大型Canvas成本与不支持格式保持明确限制。
最终E4：F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-m4-01/，总表native-acceptance-report.md、机器结果validation-result.json。
全部修改未提交、未push，保留其他任务dirty changes；私有Editor/benchmark正常退出、lease重获、Main场景hash不变、51个产品源码overlay一致。

## Resume Protocol

本计划已完成并归档；先读README/progress及相关milestone，核对HEAD/diff与实际源码，历史证据不自动代表未来行为。
M1性能已按最终Debug测量范围关闭，M4已验收。所有本任务私有宿主正常退出，GPU/Desktop lease已释放；无额外产品overlay待恢复。
不得复用历史 PID/坐标或盲目重放旧脚本；新原生验证需新目录和统一 lease，保留并行任务改动。

### M3 Relevant Files

- Editor/Inc/Widgets/RenderGraphCanvas.h、RenderGraphCanvasModel.h；对应 Editor/Src/Widgets/*.cpp。
- GraphicsAnalyzerWindow/GraphicsAnalyzerModel 的共享选择和 Graph 页接入。
- Test/RenderGraphCanvasModelSmoke.cpp、RenderGraphCanvasAcceptance.py、GraphicsAnalyzerModelSmoke.cpp、CMakeLists.txt。
