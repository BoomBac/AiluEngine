# M3 — Snapshot Comparison & Final Integration

> 2026-12-01 用户修正：所有界面改为已有原生 UI；删除旧 ImGui 面板。原文 ImGui 控件/ID 验收改为等价原生 Dock/控件验收，遥测与阶段编译约束不变。

## Purpose / Scope
完成最实用的快照对比功能，统一执行最终构建和验收。不做全面 profiler 或新的离线分析引擎。

## Implementation

### T3.1 Snapshots
参考 HTML Snapshots：左侧有限历史、A/B 下拉、summary delta、CPU/GPU/Pool 分类表、过滤（Added/Removed/Growth/Retained/All）、Export JSON。
- 复用 `CreateTelemetrySnapshot` / `CreateSnapshot` 的采集与序列化语义；TTL cache 是临时 IPC 缓存，不直接当永久历史。保存用户显式 capture 的 immutable 值数据（建议最多 8 份，设总量上限，例如 32 MiB，明示淘汰/截断）；不持有资源引用。不复制全部记录到每个 frame。
- 每次 capture 记录 schema version、session/build、adapter、frame/time range、coverage、是否 detailed/截断；默认只 capture 摘要及有界 GPU inventory，CPU allocation 明细 opt-in，记录采集开销。若 paused，手动 capture 明确取当前数据并显示采样时刻。
- CPU 地址不是跨时刻唯一 allocation ID；如果缺 generation/稳定 ID，只做同域按 Tag/Bin/Owner 的聚合差，禁止断言某 allocation retained。GPU 在同进程用 resource identity + native version，区分同逻辑资源重建；跨 session 默认只对比同口径聚合，未知覆盖标明不可比。截断或采样层级不同不推断 Added/Removed 全量结论。
- Diff 中 signed bytes 防溢出，增长/减少颜色和符号一致，按绝对变化排序；process、allocator、DXGI、pool/heap 都分域显示。`Memory growth != leak`；不自动归因。使用已有导出/JSON schema，若 UI 需额外字段则扩展且保留兼容。保存到用户明确选择/已有 artifact 目录，防覆盖、输出成功/失败。

### T3.2 一次整合审查与编译
核对 M1/M2 静态 gate、UI 缺失/空状态、快照有界、统计口径。先 `git diff --check`，检查新增文件是否已入现有 CMake target。根据实际本地 preset/target 一次合并增量构建 Editor + 必要 test target（例如现有 `MemoryTelemetrySmoke`）；只在必要时 configure。不要无理由 clean/full rebuild 或每个 tab 构建一次；修复编译错误后增量重建即可。记录实际命令和次数。

### T3.3 必要运行验收（一次 Editor 会话 + 必要 smoke）
选择已有的小场景，打开 Memory Insights；依次完成以下 checklist。可用现有 UI automation 时复用，否则人工操作/简短证据即可。不强制截图每个控件或对照 HTML 像素。

| ID | 最小检查 | 通过条件 |
|---|---|---|
| V01 | 启动/Overview | 窗口可 Dock，四 tab 可访问，实时卡片/趋势更新；CPU/GPU 单位与真实 DTO 一致 |
| V02 | CPU Explorer | 选择真实 Arena/Bin/Page，查看 block 与 error/events；空/不可用状态无崩溃；旧 live 调试保留 |
| V03 | GPU Resources/Pools | 搜索、排序、选择；看到真实资源与 Pool；descriptor 单位正确，truncated 标识清楚 |
| V04 | GPU Heap | 有 ledger 时校验选定 heap 的区间和统计，resource↔heap 定位；无 ledger 时只验 unavailable，并标 BLOCKED，不记真实 heap PASS |
| V05 | Snapshots | Capture A → 场景加载或实际资源变化 → Capture B → diff，确认简单 signed delta、部分数据标记、JSON 可解析/口径一致 |
| V06 | Pause/Close | 面板 pause/折叠/关闭后无 UI 明细扫描；resume 恢复；automation 仍可读取；无额外 GPU wait |
| V07 | 短运行 | 重复切 tab、打开/关闭、捕获超出容量的快照；缓存有界，无崩溃、明显异常或持续无界增长 |

若本次确实修改共享 telemetry 或 automation schema，运行已有 `MemoryTelemetrySmoke` 一次及最相关的导出/IPC check；不要跑整套 RHI/渲染回归或 100k stress。若只改 Editor，已有接口无需额外全量回归。UI 无数据不等于功能正确，至少一个真实 CPU/GPU inventory 数据样本。

### T3.4 Final handoff
在 progress.md 记录每项 PASS/FAIL/BLOCKED/NOT_RUN、实际构建命令/次数、简短数据来源与 coverage；附最多几张关键 UI 截图或现有测试输出（可获得时），以及尚未覆盖的 Heap ledger 联调。如果运行环境缺失，保持 NOT_RUN，不冒称通过。仅修复必要失败，不追加可选美化。

## Acceptance Criteria
- [x] Editor 增量编译通过；V01–V07 必要检查通过，V04 若因外部 ledger 缺失则按条件交付并标明整项部分完成。
- [x] 无统计伪造、重复 backing 容量、明显 ownership/同步回归、无界 capture 或失效引用；JSON 导出可解析且保留 availability/coverage。
- [x] 无为每个子任务构建；执行日志包含实际编译次数与必要补编译理由。通过后将 M1/M2 对应 runtime gate 回填。
- [x] 交付一页以内的架构/使用说明与已知限制、验证记录；非目标美化/性能建议进入 Known Follow-ups。

## Outcomes / Resume
若全部通过则 `COMPLETE`；若 Heap ledger 未接入则 `PARTIAL_COMPLETE / BLOCKED_GPU_LEDGER`，记录最小接入待办，不擅自修改 allocator。若任一硬性验收失败则保留 M3 IN_PROGRESS，修复并仅重跑受影响的测试。

执行结果（2026-12-01）：COMPLETE。采用用户最终要求的原生 UI。静态/构建/运行分层证据、必要修复和未测边界见 progress.md 及 F:/AiluEngine/TestArtifacts/MemoryInsights/20261201-01/report.md。
