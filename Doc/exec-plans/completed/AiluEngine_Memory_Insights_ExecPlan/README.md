# AiluEngine · Memory Insights — ExecPlan

> 状态：COMPLETE · 版本 1.1 · 2026-12-01（用户修正：原生 UI，删除旧 ImGui 面板）
> 执行目标：以最快速度把现有 Allocator Debug 升级为统一 CPU/GPU Memory Insights 工作区，保留专业调试能力，不另建内存诊断系统。
> UI 参考：同目录 `memory-insights.html`，完全离线，包含交互与示例数据；布局/颜色/操作语义为参考，不要求像素级复刻。

## Purpose

提供从全局内存趋势到 CPU Page、GPU Heap Range、资源和快照差异的连续诊断路径。开发者可快速定位内存增长、资源占用、池缓存、待回收区域与碎片。以现有 Memory Diagnostics 为唯一数据来源，不干预生产资源生命周期。

## Scope

- 一个原生可 Dock 的 `Memory Insights` 窗口，替代并删除原 ImGui Allocator Debug；复用现有 DockWindow / UI 控件 / UITableElement / UIRenderer。旧 ImGui ID 不再保留（用户明确授权）。
- Overview：Process/CPU allocator/DXGI/GPU allocator 的独立口径、共享时间轴、生命周期 marker、分类与跳转。
- CPU：复用 Bin/Arena/Page/Events/Live Allocations 与错误统计，整理为 Explorer；Frame/Scratch 等以真实已有遥测为准。
- GPU：Resource inventory、Pool 视图、GPU Heap/Allocation 区间图与双向定位；支持 committed/placed/external、pending retire。
- Snapshots：手动有界快照、A/B 对比、过滤与 JSON 导出；可比性及采样覆盖显式展示。

## Non-goals

不开发独立内存 profiler、ETW 采集/符号解析、跨进程 attach、完整 allocation trace、内存清理/压缩按钮、自动修复、复杂 Treemap/ImPlot 依赖、通用可视化框架或新的 GPU allocator；不改 RenderGraph、RHI 生命周期、分配器算法、GPU 同步/资源所有权。不做像素级比对、额外全量 benchmark matrix、逐控件测试。可视化不等于改变 allocator 的运行策略。

## Architecture Constraints

1. `MemoryDebugService` 是采集协调入口；复用已有 DTO 与 automation/离线导出约定。Editor 仅缓存值类型快照、筛选/排序、绘制，不持有资源/Heap/Allocator 内部指针，不引用 DX12 类型。不要为 UI 再造常驻 sampler 或 registry。
2. 按用户最新指示删除旧 ImGui 面板，原生 `MemoryInsightsWindow` 及三个小型面板 helper 复用数据逻辑；仅在确有阅读/编译隔离价值时拆少量 `.cpp`，不引入通用 UI framework、插件系统或虚类层级。
3. UI 使用已有原生 theme、DockWindow、布局控件、虚拟化 UITableElement。趋势图与 Heap 条用 UIRenderer 实现，不接入新的绘图库。颜色为语义色，随 Editor 主题调整。
4. 快照采集读取有界 DTO，遵守既有锁、owner 线程与 frame-safe point；不调用 `WaitForGpu/WaitForFence` 来生成 UI 数据。不得因面板隐藏或 Pause 而停止 Automation/其他采集消费者。
5. 同一数值注明 domain、unit、coverage、采样时间。CPU private commit/working set、Allocator requested/reserved、DXGI usage/budget 与 GPU heap ledger 不可相加。资源、Pool、Heap 视图可能共享 backing；不重复计入物理容量。Descriptor count 与 byte 不混算。
6. GPU allocator 尚未接入时允许真实 `Unavailable / Awaiting GPU allocator telemetry`，禁止模拟真实数据、猜测 Heap Offset、将 resource pointer 当 heap id；GPU Heap 最终集成有依赖时必须单列状态，不虚报完成。
7. C++ 命名沿项目规范，局部变量小写下划线、成员 `_snake_case`、静态变量 `s...`、常量 `kCamelCase`、类型/函数 CamelCase；约 160 列。避免扩大公共头文件依赖和大范围格式化。

## Baseline

2026-11-30 GitHub master 源码已确认（搜索索引对应 `34fc58931e60c8319943f78ff38a4d0e016ff35b`；实际工作树以 executor 开始时为准）：

| 已有设施 | 复用方式 |
|---|---|
| `AllocatorDebugPanel.cpp` | 现有 summary、trend、Bin、Arena、Page grid、events、error/live allocation |
| `MemoryDebugService` | Tick、CurrentSnapshot、Timeline、RecentEvents、CreateSnapshot、Engine stats/inventory、bounded TTL snapshot cache |
| `MemoryDebugTypes.h` | CPU Global/Bin/Arena/Page/Allocation/Event/Timeline DTO |
| `MemoryTelemetryTypes.h` | Process、Allocator、DXGI、Pool、CPU asset、GPU inventory、marker DTO |
| `GpuResourceRegistry` | 逻辑资源 inventory（不代表 allocator ledger） |
| `Tools/MemoryDiagnostics` | 已有快照/离线 diff/JSON 与可比性规则 |
| GPU Memory Allocator ExecPlan | M5 约定 allocator ledger、Heap/range telemetry；本任务只消费其产出 |

已知限制：当前 panel visibility 会触发 CPU detailed capture；旧 timeline 仅 CPU；旧 UI 直接查询 Page；现有 TTL cache 不是用户持久快照；inventory 可能截断；当前源码没有证据表明新 Heap allocator 已落地。M1 开始前重新核对，避免覆盖并行开发成果。无需额外基线全量编译。

## Target Outcome

- 初次打开默认 Overview，CPU/GPU 独立趋势、明确预算和统计覆盖；四个 tab 与 HTML 结构一致。
- CPU 可从 allocator/arena/bin 进入 Page，保留原有错误和分配事件调试。
- GPU 可搜索/筛选/排序资源，观察 Pool；真实 heap ledger 可用时显示准确的区间图、选中资源定位 heap/allocation，反向定位关联资源。
- Snapshots 能保留两份以上用户快照并 A/B 对比，不受短期 IPC TTL 直接影响，导出真实数据。
- 默认低频计数；关闭/折叠不做面板明细扫描；无新 GPU wait、无无界增长。

## Relevant Files

```text
Editor/Inc/Widgets/MemoryInsightsWindow.h
Editor/Src/Widgets/MemoryInsightsWindow.cpp
Editor/Src/Widgets/EditorLayer.cpp
Engine/Inc/Framework/Common/MemoryDebugTypes.h
Engine/Inc/Framework/Common/MemoryTelemetryTypes.h
Engine/Inc/Framework/Common/MemoryDebugService.h
Engine/Src/Framework/Common/MemoryDebugService.cpp
Engine/Inc/Framework/Common/Allocator.hpp
Engine/Src/Framework/Common/Allocator.cpp
Engine/Src/Render/GpuResource.cpp
Engine/Inc/Render/GraphicsContext.h
Engine/Src/RHI/DX12/D3DContext.cpp
Engine/Src/Render/FrameResource.cpp
Editor/Src/Automation/AutomationEditorService.cpp
Tools/MemoryDiagnostics/
Test/MemoryTelemetrySmoke.cpp
Test/MemoryDiagnosticFixture.cpp
Doc/AiluEngine_Allocator_Debug_Panel_Design.md
```
GPU allocator 新增文件/接口由其当前分支决定；不要预设不存在的类名。上述文件是定位入口而非全部必须改动。

## Milestones

| 阶段 | 详细文件 | 独立验收 | 编译安排 |
|---|---|---|---|
| M1 | `m1-workspace-cpu.md` | Workspace、Overview、CPU 迁移及采集契约完整；静态检查 | 默认不编译 |
| M2 | `m2-gpu-explorer.md` | GPU Resource/Pool/Heap 数据语义、区间与交互实现；静态/纯数据检查 | 默认不编译 |
| M3 | `m3-snapshots-final.md` | Snapshot 对比及一次最终集成验收 | 一次合并增量 Debug 构建，按失败需要追加 |

### 全局执行与验收规则（速度优先）

- 每阶段完成其 Acceptance Criteria 后才进入下一阶段。M1/M2 的 gate 是源码/接口审查及能直接运行的轻量检查，不冒称 native runtime 已通过；实际运行统一在 M3 验证。M1/M2 可标记 `STATIC_PASS`，M3 通过后标记对应 `RUNTIME_PASS`。若 M3 发现前阶段错误，回退相关阶段状态、修复并针对性复验。
- 不为每个 Task/文件/小修改运行 CMake configure/build、Debug/Release 双构建、全量测试。开始先检查已有 build cache/preset 和未提交变更；尽量用静态检查、diff、自带纯数据 fixture。最终优先 `cmake --build --preset build-debug` 的现有 Editor target + 必要测试 target（核对本地真实 target，复用同一个 build tree）；仅新增源文件确需时 configure。允许必要的中间 targeted compile 解决接口不确定性，但要写原因。
- 最终只跑一次精简功能 smoke（4 tab、CPU page、GPU heap/resource、A/B diff、pause/close、正常/缺失数据）；若已有 `MemoryTelemetrySmoke` 可复用则运行一次；只在修改相关语义时运行对应额外测试。不存在 GPU allocator 则验证 fallback，标记 heap integration BLOCKED，不自行实现它。
- 硬性阻塞：错误统计/重复计数、崩溃、访问失效指针、锁/等待回归、无限采集/内存增长、编译失败、必要功能缺失。性能仅做短时间观察与调用次数检查，不额外构建完整基准，不为达到主观 FPS 目标循环优化。
- 不因发现可选美化或非目标缺陷而扩大范围。把非阻塞问题记录为 Known Follow-ups。不得改测试 oracle、伪造结果或将 NOT_RUN 写 PASS。

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes

见 `progress.md`（执行时实时维护）。

## Known Follow-ups

- GPU allocator 尚未接入时的真实 Heap range 联调；完整资源 owner/tag 归因不足时展示 unknown/partial，不扩大内存追踪。
- 复杂 Treemap、跨进程/跨会话 diff、深度 allocation history、Graphics Debugger 跳转可后续实施；已有稳定跳转接口时才接入。

## Resume Protocol

每次启动/compaction 后只读取本文件、`progress.md` 与 Current Milestone 文件；需要 UI 时打开对应 HTML tab 或查阅 HTML 源码。核对工作树与阶段 gate；从 Next Step 继续，不重复已通过的编译/验收，除非相关代码发生变化。阶段结束先记录证据与 blocker，M3 完成后提交简短交付说明：实际功能、统计覆盖、未支持项、验证命令与结果。
