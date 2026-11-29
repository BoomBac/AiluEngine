# M0 — Current Source & Integration Audit

## Purpose

固定当前主干的实现基线、并行写域、Capture 数据契约和验收 oracle。本文是 M0 审计结果；唯一阶段状态仍由 `progress.md` 维护。

## Scope / Non-goals

- 审计 FrameCapture、RenderGraph snapshot、S7 离线消费者及 S3/S5 并行环境。
- 指定 M1–M4 的最小写域；不修改其他任务的实现、进度、测量契约或历史验收。
- 本文的源码检查不代替 Debug 构建、运行、图像或实际视觉验收。

## Architecture Constraints

- 本次用户明确要求在当前主干实施本 ExecPlan；使用 `master`，不按原 M0 示例另建实现 worktree。
- 主任务作为主干维护者变更，唯一拥有本计划所需 FrameCapture / RenderGraph 公共字段和原生工作台集成；无须再次请求一般实现许可。
- S7 保持只读离线消费者；S3/S5 保持各自 worktree、写域、fixture、build/artifacts 和 runtime。只读审计子代理不改产品源码。
- 最终 Capture 只能保存 value DTO，不能保留 Graph、Pass、CommandBuffer 或 transient resource 裸指针。
- Graph dependency 来自编译器 ResourceVersion producer/consumers，不能由资源名、Pass 名或显示顺序推导。
- UI 前须读取 UI design/layout 和实际视觉验证契约；Editor/GPU/桌面输入遵循现有独占预约，启动私有配置、项目和 session。

## Baseline

审计日期：2026-11-28，Asia/Hong_Kong。

| 项目 | 实际值 |
|---|---|
| HEAD | `edab2647b7d00a467e8dfcad38e136119fa9c3f0` |
| Branch | `master` |
| Checkout | `C:/Users/BoomBac/OneDrive/AiluEngine` |
| Configure / Build | `debug` / `cmake --build --preset build-debug` |
| Main build | `F:/AiluEngine/build/debug` |
| Main artifacts | `F:/AiluEngine/artifacts` |
| CMake cache source | `C:/Users/BoomBac/OneDrive/AiluEngine` |
| Test output root | `F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/<run-id>/` |

初始已有 dirty，保持原样：`Editor/dock_layout.json`、根 `README.md`、`Test/BenchmarkUsage.md`、`Test/ProfilingUsage.md`。
初始 untracked：本 Graphics Analyzer 计划目录、`Test/PerformanceTesting.md`。计划是已有用户输入，不视为可删除的临时文件。

普通 `git status --short` 因 `Engine/Ext/DirectXTex` 子模块 gitdir 访问拒绝而失败；随后
`git status --short --ignore-submodules` 成功。此审计覆盖主仓库，不声称已检查所有子模块内部 dirty。

源码阅读参考 `34fc5893`、S7 文档参考 `61d80838` 均不代替本地实际 HEAD。S7 实施冻结基线是 `b1fc386c`，其功能已合入当前主干。

## Current Source / Data Flow

### Capture ownership and publication

`FrameCaptureService::RequestCapture` 清除旧 published capture 并进入 Armed；`BeginFrame` 创建 session、保存 frame index 并发布活动 session。
Worker 使用各自 writer/chunk；finalizer 在录制已停止后合并 event/payload/string/object 索引，`LatestCapture` 返回只读共享引用。
Finalizer 按 submission/chunk 排序并 remap 后再排序事件，`event_id` 不是最终 events vector 的下标。基线 session frame index 尚未复制到最终 Capture。
`FrameCaptureService::FinalizeFrame` 保存截断、CPU memory 与递增 revision，然后发布 Ready 并销毁 session。

源码入口：`Engine/Src/Render/FrameDebugger/FrameCaptureService.cpp`；`FrameCaptureSession.cpp`；`FrameCaptureWriter.cpp`；
`FrameCaptureFinalizer.cpp`；`Engine/Src/RHI/DX12/D3DContext.cpp`。

基线 Session 的 BeginFrame 在 D3D async worker 开始 drain、以及 D3D EndFrame 路径才触发，晚于主线程 Graph 的 CPU 构建/Execute。
因此 M1 必须在 `RenderPipeline::Render` 等待前一帧录制完成后、当前帧任何 Graph 执行之前启动 session，删除 D3D 的 late BeginFrame。
直接使用低层 D3D 的受控 fixture 必须显式 BeginFrame，避免隐式启动时机掩盖不完整捕获。

Finalize 仍由 `GpuCommandWorker::EndFrame` 在当前帧录制任务全部 join 并读取任务结果后执行；这是 CPU recording 完成，不代表 GPU 已完成。
基线 CancelCapture 立即删除 session，仅在 joined 调用点安全。M1 保留这个显式 joined-recorders 契约；已有 backend error/stop 调用点先 join，测试的 queued cancel 尚无活动 writer，不扩展为任意线程取消 API。
不允许用一个原子 raw pointer 交换就推断没有并发使用者。

### Graph execution and snapshot

`RenderGraph::Execute` 执行 Compile、PrepareResources、生成 debug snapshot、记录 pass command 并入队。
Compile/prepare 失败已有状态快照路径；成功返回只证明 CPU graph 录制/入队。
`EndFrame` 释放 executor captures 和临时 pass/resource 图数据；GPU native packet/fence 的 lifetime 独立。
基线 `CapturePassMetadata` 借用 Graph/CompiledPass，而 Renderer Execute 后随即 EndScene/Graph.EndFrame 清理；
M1 将 metadata 改为 command packet 持有的 immutable owned value，worker 不再延迟解引用已清理的 Graph 数据。

`RenderGraphDebugSnapshot` 已包含 frame/view/camera/execution、pass record/sorted index、texture physical desc 和 pass access；
buffer access 已进入 pass access，但 texture 列表不是完整 buffer 描述列表。Renderer 当前按 View 保存最新 live snapshot，不能作为历史 capture。

`RenderGraph::Compile` 从每个 resource version 的 producer 到每个 consumer 建依赖；无 producer 的 imported 初始版本不产生 pass edge。
编译统计将同一 pass pair 去重，不能拿 `_dependency_edge_count` 直接当保留资源版本的逻辑边数。
Capture dependency 应保留所有不同 resource handle/version；相同端点的多条资源边不得合并。

原 `_execution_id` 在每个 RenderGraph 对象内递增；Renderer graph 和 output graph 的局部 execution 数可能相同。
M1 必须让 capture 内 execution identity 区分不同 Graph 对象的执行，或显式增加 graph identity；不能仅假定局部计数全局唯一。

## Identity / Merge Contract

| 对象 | 稳定身份 / 语义 |
|---|---|
| Capture | `capture_revision` + session `frame_index` |
| View | `view_id`；camera/scene/request/slice 元数据只作来源描述 |
| Graph execution | Capture 内唯一 execution identity；保留 live 原 execution 时明确其局部语义 |
| Pass | Capture + View + Graph execution + `pass_record_index` |
| Display order | `sorted_index`，不作为唯一键；同级拓扑顺序不保证稳定 |
| Resource | Capture + View + Graph execution + `RGHandle(id, version)` |
| Event | `capture_revision` + finalized `event_id` |
| Access | Pass identity + `access_index` + `is_output` + mip/slice range |

Session 按 execution 追加 value snapshot，而非按 View 覆盖；Finalize 将同一 Session 的多 View/多 execution 一并移入 Capture。
Pass event 的 payload index 继续经现有 finalizer remap；pass capture 保存标量身份供反向映射，禁止名称匹配。
新 snapshot 的 strings/vector 必须计入 capture CPU budget，超限标记 truncated，失败状态不能伪造成空 DAG 成功。
Capture 未启用时不能为新 capture 数据创建 writer、复制 snapshot 或生成字符串；已有 live debug 成本另行报告。

为避免 `FrameCapture.h` 引入整个可变 Graph，将 snapshot DTO 移至轻量
`Engine/Inc/Render/RenderGraph/RenderGraphSnapshot.h`，由 Graph 和 Capture 共同包含。保留原命名空间和现有字段语义。
可变声明 `ResourceAccess` 保留在 RenderGraph.h；诊断使用 `RenderGraphAccessSnapshot` 保存 usage/load/store/subresource 值，
不让只读消费者间接引入 CoreType 的 shader registry/reflection 导出与 Debug Assert 链接依赖。

## S7 / Parallel Ownership

### S7 compatibility

S7 实际交付为 `Tools/DiagnosticsDashboard` 离线 CLI/HTML、native immutable exporter 和 CPU fixture。
`S7-diagnostics/progress.md` 明确没有 Editor panel/shared glue；其 M2 的 DOT 是 pass/resource access 二部图，并非完整编译 DAG。

`Tools/DiagnosticsDashboard/native/CaptureExporter.h` 只读现有 FrameCapture methods/fields，输出自有 `capture_schema_version=1`。
`capture.py::LoadFrameCapture` 明确校验该版本和 producer；不能擅自把新的内存 Capture 结构宣称为同一磁盘格式的新语义。

兼容策略：新 Engine 字段默认初始化并追加；保留旧枚举数值、payload、访问区间和 remap 语义。S7 exporter/JSON v1 保持不变。
未来 S7 接收跨 View Graph 数据须单独扩展自身版本化 exporter/adapter；旧 v1 handle/version 无 graph 作用域，不得用于 Analyzer 联动。
M1 后编译/运行已有 native exporter fixture 和相关 offline 回归，核实 additive 变更仍兼容。

### S3 / S5 isolation

共同基线：`edab2647`；suite：`F:/AiluEngine/Parallel/ai-peripheral-wave3-edab2647`。

| Task | Worktree | Build / artifacts | 当前独立状态 |
|---|---|---|---|
| S3 | suite `worktrees/s3` | suite `build/s3`、`artifacts/s3` | M0–M2 PASS，下一步 M3 |
| S5 | suite `worktrees/s5` | suite `build/s5`、`artifacts/s5` | M0–M4 独立 PASS，主干集成另计 |

实际 task manifests、CMakeUserPresets 和 CMakeCache source/artifact paths 三者一致；不与主干 build/artifacts 重叠。
S3 只改具体资源编辑器/private helpers；当前 branch diff 未改 `TexturePreviewWidget`，但其写域存在潜在交集，Analyzer 只读复用它。
S3 请求的 DockManager host 修复和 Engine CPU texture read 修复均未应用，本计划不顺手处理。
S5 仅 Samples、SampleProjects、GameSamples 及自己的计划目录，无产品源码交集。
主任务不修改其他分支、不合并、不重置、不清理、不替其他任务记录 PASS；共享注册由主任务串行处理。

## Milestones / Exact Write Allowlist

以下为用户本次主干实施授权下的本任务写域。遇到新文件需求先在本文记录必要性；不据此扩大整个 subsystem。
生成 reflection 文件只经正常 code-generation/build 更新，不手写。

### M0

- 本计划目录 `README.md`、`progress.md`、`m0-integration-and-data-contract.md`、`m0-audit.md`。
- 本计划其他 milestone 文件仅更新本阶段明确决策和对应阶段实际进度；其他 ExecPlan 只读。

### M1

- `Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`
- `Engine/Inc/Render/FrameDebugger/FrameCapture.h`
- `Engine/Inc/Render/FrameDebugger/FrameCaptureSession.h`
- `Engine/Inc/Render/FrameDebugger/FrameCaptureWriter.h`
- `Engine/Src/Render/FrameDebugger/FrameCaptureService.cpp`
- `Engine/Src/Render/FrameDebugger/FrameCaptureFinalizer.cpp`
- `Engine/Src/Render/FrameDebugger/FrameCaptureSession.cpp`
- `Engine/Src/Render/FrameDebugger/FrameCaptureWriter.cpp`
- `Engine/Inc/Render/RenderGraph/RenderGraphSnapshot.h`（新增轻量 value DTO header）
- `Engine/Inc/Render/RenderGraph/RenderGraph.h`
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`
- `Engine/Src/Render/RenderPipeline.cpp`（在当前帧 Graph 执行前启动 Session）
- `Engine/Src/RHI/DX12/D3DContext.cpp`（pass 标量身份、移除 late BeginFrame）
- `Test/RhiCommandPacketValidation.h`（低层 fixture 显式 BeginFrame）
- `Test/RhiValidation.cpp`（新 case 注册）
- `Test/GraphicsAnalyzerCaptureValidation.h`（新增受控 fixture）
- `Test/RenderCaptureAcceptance.h`、`Test/RhiRenderGraphValidation.h`（仅对应回归/contract）

### M2

- 新增 `Editor/Inc/Widgets/GraphicsAnalyzerWindow.h`、`Editor/Src/Widgets/GraphicsAnalyzerWindow.cpp`。
- `Editor/Inc/Widgets/FrameDebuggerWindow.h`、`Editor/Src/Widgets/FrameDebuggerWindow.cpp`。
- `Editor/Inc/Widgets/RenderGraphTextureWindow.h`、`Editor/Src/Widgets/RenderGraphTextureWindow.cpp`。
- `Editor/Src/Widgets/EditorLayer.cpp`（原生菜单注册）。
- 新增 `Editor/Inc/GraphicsAnalyzer/**`、`Editor/Src/GraphicsAnalyzer/**`，仅本工作台私有 selection/inspector helpers。
- 新增 `Test/GraphicsAnalyzer/**`，仅本工作台回归；`TexturePreviewWidget`、共享 UI/主题/布局只读。
- 实际轻量 helper 文件使用同目录 `Widgets/GraphicsAnalyzerModel.h/.cpp`、`GraphicsAnalyzerPreviewState.h/.cpp`、
  `FrameDebuggerPanel.h/.cpp`、`RenderGraphTexturePanel.h/.cpp`；测试为 `Test/GraphicsAnalyzerModelSmoke.cpp`。
- 原生验收专用 `Test/GraphicsAnalyzerAcceptance.py` 与 `Test/GraphicsAnalyzerFixture.py`：限定调用者私有 project/PID，
  串行 RPC、实际原生输入与截图；不启动/终止外部 Editor，不保存测试 scene。GPU/Desktop lease 和本任务 Editor 生命周期由主任务宿主管理。
- `Editor/Inc/EditorApp.h`、`Editor/Src/EditorApp.cpp`：应用持有轻量归属状态；`Test/CMakeLists.txt`：独立 CPU 测试注册。
- `RenderGraphImageCaptureBridge.h/.cpp` 和 `RenderGraph.h/.cpp`：既有未来 live PNG 导出的可选 View/pass record filter，避免跨 View 误捕获。
  精确集成记录见 `integration-request.md`；不改 snapshot schema 或 GPU copy。

### M3

- 新增 `Editor/Inc/Graph/RenderGraphCanvas.h`、`Editor/Src/Graph/RenderGraphCanvas.cpp`。
- M2 的 Analyzer window/private helpers 和直接相关测试。
- 通用 `GraphCanvas`、`GraphDocument`、`GraphAsset` 只读，不构造假 GraphDocument。

### M4

- `Engine/Inc/Render/RenderGraph/DebugTexturePreviewTypes.h`。
- `Engine/Inc/Render/RenderGraph/RenderGraphTextureDebugger.h`、`Engine/Src/Render/RenderGraph/RenderGraphTextureDebugger.cpp`。
- `Engine/Inc/Render/Renderer.h`、`Engine/Src/Render/Renderer.cpp`。
- M1 的 Capture / Graph 文件及 M2/M3 的 Analyzer 文件，仅历史预览和生命周期协议所需改动。
- 本任务测试及直接相关 RenderCapture/RenderGraph acceptance。

### Serial integration

- 必要的 `Test/CMakeLists.txt` 注册；如 glob 已覆盖则不修改。
- `Doc/architecture/render-graph.md`、`Doc/architecture/rendering.md`，只同步实际完成后的长期事实。
- 不修改 CMakePresets、第三方依赖、共享 UI/主题/布局、其他任务进度、S7 数据 producer/adapter。

## Acceptance Fixture / Oracle

受控主 fixture：同一 frame、两个 View、三次 graph execution；其中一个 View 执行两次，各 execution 使用相同 Pass/Resource 显示名称。
独立 Graph 对象使用重叠局部 execution 序号，检验 capture execution identity 不串联。每个 execution 有四个 Pass（record index 0–3）：

| Pass | 读 | 写 |
|---|---|---|
| P0 / 0 | imported B.v0 | A.v1、buffer.v1 |
| P1 / 1 | A.v1、buffer.v1 | — |
| P2 / 2 | A.v1 | B.v1 |
| P3 / 3 | B.v1、buffer.v1 | final A.v2 |

A 与 B 是同名 `GA duplicate resource` 的独立 imported handle；所有 Pass 均名为 `GA duplicate pass`。
逻辑 dependency **恰好五条**：P0→P1/A.v1、P0→P1/buffer.v1、P0→P2/A.v1、P0→P3/buffer.v1、P2→P3/B.v1。
编译 pass-pair 统计为四条，不能与五条 resource logical edges 混淆。B.v0 无本 Graph producer；A.v2 无 consumer。
View 顺序为 101、202、101；重复 View 保留两个 execution。同级节点的 sorted index 不固定，oracle 比较 record identity 的边集合，
不将哈希容器遍历顺序固定成要求。
所有 execution 合计 12 pass snapshot、15 resource logical edges；若运行 fixture 分为独立子 case，逐 case 保存同等覆盖与准确计数。

至少一条目标 Pass 的 Draw/Dispatch event 和一条 Barrier；event payload 最终指向相同 execution/pass identity。
并行 writer/chunk 顺序打乱后仍按 identity 验证，不要求 final event vector 恰好等于声明顺序。

负向 case：compile failure、prepare/resource failure（可控时）、CPU budget truncation、取消、无 capture、重复名称、不同资源版本。
销毁 Graph/EndFrame 后读取 Capture，值不变且无裸指针；历史纹理像素留给 M4，不在 M1 假称已支持。

## Current Milestone / Progress

M0 源码与集成审计已形成本文；M0 Gate 和下一阶段状态由主任务在 `progress.md` 汇总，本文不单独宣布产品功能 PASS。

## Decision Log

- D0.4：按用户当前指令在 master 实施，替代原建议新 worktree；只读子代理不产生共享源码写入。
- D0.5：Graphics Analyzer 主任务唯一拥有所需公共 Capture/Graph 修改；S7 保持离线只读消费，旧 JSON v1 保持兼容。
- D0.6：Session 启动移到当前 frame Graph 执行之前，低层测试显式启动；worker Finalize 保持录制完成边界。
- D0.7：新增轻量 RenderGraphSnapshot header 共享 value types，不让 FrameCapture 依赖可变 Graph 整体。

## Surprises & Discoveries

- 主仓库普通 status 被 DirectXTex 子模块权限阻断，ignore-submodules 成功；不能将后者报告成子模块全洁净。
- S7 计划曾有可选 Editor panel，实际交付没有；无重复原生 panel 需要迁移。
- compile stats 的 pass-pair edge 与可视化所需 resource-version edge 数不同。
- Graph 局部 execution 计数跨 Graph 实例不唯一，必须在 Capture 契约中解决。

## Validation

已运行只读检查：主仓库 branch/HEAD/status、worktree 列表、主干 CMakeCache、S3/S5 task manifests/presets/cache、S7 exporter/adapter 与任务协议。
已阅读 M0 要求的 S7 README/progress/M0/M2/M4 和 PARALLEL_PROTOCOL。
构建、自动化运行、Editor/GPU、capture transport、图像数值和实际视觉均不是本文的审计结果；各阶段另行记录实际命令、exit 和证据。

## Known Follow-ups / Outcomes

S3 的共享 Dock/CPU texture 请求保持原状态；S7 的新 Graph 导出格式需求若出现，由独立兼容变更处理。
性能开销不在 M0 作承诺；Capture-off A/B 数据、GPU lifetime/预算与最终 UI 实际验收按后续 Gate 执行。
本审计仅交付可执行边界和 oracle，不生成临时测试产物、不修改产品代码。

## Resume Protocol

读取 README、progress、当前 milestone 和本文相关契约；检查实际 git diff、正在运行的构建/Editor、独占预约。
不得从本文推断后续阶段已通过；新发现的跨 Graph 身份、budget 或 writer lifetime 问题先修正契约与 oracle，再进入对应实现。

M1 additional exact files: Engine/Inc/Render/RenderGraph/RenderGraphFwd.h and Engine/Src/Render/RenderGraph/RenderGraphTextureDebugger.cpp for explicit internal-debugger pass classification. No S3-owned TexturePreviewWidget change.

M1 native test exposed that barrier DTO/writer existed but no production call recorded barriers. Added exact write permission for Engine/Src/RHI/DX12/D3DCommandBuffer.cpp: capture surviving transition/UAV barriers at FlushResourceBarriers, leaving barrier scheduling and resource ownership intact. Aliasing/reconciliation capture remains explicitly unsupported.
