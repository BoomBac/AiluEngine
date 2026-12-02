# M1 — Workspace、Overview、CPU Explorer

> 2026-12-01 用户修正：所有界面改为已有原生 UI；删除旧 ImGui 面板。原文 ImGui 控件/ID 验收改为等价原生 Dock/控件验收，遥测与阶段编译约束不变。

## Purpose / Scope
重组现有面板与采集，不重写 CPU allocator。最终四个顶级 tab 共享 toolbar，CPU 功能完整迁移。GPU/Snapshots 在本阶段可以有真实的待实现入口，不宣称功能完成。

## Implementation

### T1.1 快速源码审计（无构建）
读取 README 列出的现有文件，检查 git status、现有 build preset，确认 GPU allocator telemetry 是否已合并；记录实际数据来源/coverage。定位旧 window/menu、theme 与 `MemoryDebugService::Tick`。保留 `ShowAllocatorDebugPanelWindow(bool*)` 调用边界与 docking ID，菜单显示 Memory Insights。不要删除旧 Allocator 调试功能。

### T1.2 Workspace
使用 `memory-insights.html` 的 Overview / CPU Memory 布局为准。一个 toolbar：运行/暂停、刷新频率（默认 2 Hz、可选 1/5 Hz、手动）、Capture Snapshot（M3 实现）、主题遵循 Editor、状态/最后采样时间；tab 保持选择，切换不重置筛选。
- 暂停仅冻结此面板的自动刷新和时间轴（显式 refresh/capture 仍可运行），不直接暂停共享 Service/Automation。若现有 `SetPaused` 是全局语义，不借用它实现局部暂停。
- 折叠/隐藏停止 UI 主动采样，通知 detailed visibility 仅在 CPU 详情实际可见时调用；保留原有其他 consumer 的采集能力。
- UI state 只存 stable ID、数值快照、筛选条件；不持有 native COM/指针，也不在每帧 ImGui draw 中查询全量数据。

### T1.3 Overview / unified timeline
默认低频 `CaptureEngineStats(true)`，沿用既有 telemetry。卡片：Process private commit/WS；CPU requested/reserved；DXGI local usage/budget（non-local 单列）；GPU Heap live/capacity（可用才显示）。提供预算/使用率条。
- 共享时间轴用固定容量（建议 600 样本，2 Hz 约 5 分钟），以真实采样时刻/帧号绘图，不用 frame_count 推测时间。默认显示最近 120s。采样间隔变化不把 X 轴画成等距帧；可选择 series；tooltip 同时展示该时间点数值。避免每次移动全量历史；可复用现有 ring/添加小型值 ring。
- Lifecycle marker（scene load/unload、Play/Stop、Resize 等）直接来自 `RecentMarkers`，同一时间域才关联，避免重复 marker；允许 tooltip 查看 detail。CPU Alloc/s/Free/s 仅在相同计数来源且 delta 非负时算，首次 sample 标 N/A。
- Breakdown 默认使用已有真实分类/统计；若没有低成本按 Tag 汇总，就用 CPU asset payload、已知分配器/Pool 或显示 `Detailed capture required`，不要默认全量扫描。GPU type/owner breakdown 同理，允许手动 refresh/进入 GPU 页更新，并标注 snapshot freshness。不要将分类估计冒充完整总量。条形图足够，Treemap 非必需。

### T1.4 CPU Explorer
使用现有 `AllocatorSnapshot` / `AllocatorPageSnapshot` / `RecentEvents`，迁移为 `Allocators/Pages/Allocations/Events` 子视图。左侧可选择 allocator/arena/bin/page，主区表格与 page grid，右侧 inspector。较窄窗口允许折叠 Inspector。
- 保留 Bin 行的 size、page counts、requested/reserved、active/free/remote free，Arena/thread、page block grid、错误计数、Show Empty/System、源码/Tag/线程/size 过滤；不要重新实现 CPU allocator。
- 只有在 CPU 明细视图访问时请求 Bin/Arena/Events；选中 Page 才按需 capture（不每 draw），Page 被释放/复用时安全清空或标 stale；仅 UI 选择通过 address + 可用 generation/采样 epoch 校验，绝不解引用旧地址。
- Live Allocations 需显式启用/捕获，保留现有 track 能力；若 Release 不支持明细，显示 reason。排序/筛选仅对已经采集的快照做，不重复复制大列表；长表用 ImGuiListClipper。
- Frame Allocator、Scratch Allocator 等仅展示真实存在的数据，未知不填零；保留旧 `Invalid Free / Double Free / Guard Corruption / Dropped Events`。CPU reserved/requested ratio 命名为 overhead ratio，不能当 GPU external fragmentation。

## Acceptance Criteria（本阶段静态门禁）
- [x] 原入口仍可找到，四 tab、统一 toolbar、Overview/CPU 代码可达；旧 CPU 调试项未无意删除。
- [x] 对照真实 DTO，核对每个指标来源、单位、availability；timeline/history 有界，UI pause/close 不干扰其他 consumer；无新 GPU wait 或 runtime ownership。
- [x] 代码 review 检查 ImGui Begin/End、Table/Child 配对，稳定 ID、N/A 与空列表分支，`git diff --check` 通过。
- [x] 若已有无需编译的纯数据检查，可直接运行；不为本阶段额外构建。记录 `STATIC_PASS`，运行验收保持 NOT_RUN。

## Validation / Outcome
M3 统一运行：打开面板、切 CPU 页面、选择 Bin/Page、查看 Events、切回 Overview，验证一段时间轴采样及窗口折叠/暂停。若发现问题回到 M1 修复。完成后更新 progress.md，进入 M2。

执行结果（2026-12-01）：COMPLETE。采用用户最终要求的原生 UI。静态/构建/运行分层证据、必要修复和未测边界见 progress.md 及 F:/AiluEngine/TestArtifacts/MemoryInsights/20261201-01/report.md。
