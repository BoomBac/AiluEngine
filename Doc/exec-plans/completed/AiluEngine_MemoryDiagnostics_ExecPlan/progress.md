# Memory Diagnostics — Progress

## Current Milestone

COMPLETE — M0–M7 全部完成并验证通过；已交付至 `Tools/MemoryDiagnostics/`（`README.md`、`docs/agent-playbook.md`、`VALIDATION.md`）。

## Progress

- [x] M0 保全现有采集和分析脚本、建立历史证据索引、离线复算
- [x] M1 CLI、Schema、L0/L1
- [x] M2 Heap Attribution / Accounting
- [x] M3 VirtualAlloc / VAD / WDDM
- [x] M4 Engine Telemetry / Inventory
- [x] M5 Diff / Growth / Diagnosis Rules
- [x] M6 Validation / Benchmark
- [x] M7 Agent Integration / Delivery

每项结束后更新状态、实际代码位置、命令与验收产物，不删改历史结果。建议用 milestone-local `validation.json`/`validation.md` 保存详细矩阵，本页只保留索引和关键决策。

## Decision Log

| ID | 决策 | 来源/状态 |
|---|---|---|
| D001 | 任务目标是长期诊断系统，不是优化本次运行的内存数值。 | 用户明确要求 |
| D002 | M0 优先保全原 Agent 的成果；M0–M3 不动 Engine 正常运行路径。 | 计划约束 |
| D003 | 外部 CLI 为主入口；引擎只提供业务语义；离线重算和可信度为一等能力。 | 计划约束 |
| D004 | L0/L1 默认、L2/L3 显式深度采集，跨运行仅允许对照/关联。 | 计划约束 |
| D005 | 推荐 Python CLI + 既有工具和脚本，不强制重写；M0 可记录等效实现路径。 | 建议，待 Agent 核实 |
| D006 | 本期不开发独立复杂 Memory Profiler UI；M7 可提供薄视图，Automation/CLI 必须可用。 | 计划范围 |
| D007 | M0 的历史脚本保留原样副本。复算在独立输出树中运行，冻结堆与活动进程保留各自的样本身份。 | M0 验收通过 |
| D008 | M1 使用 Python 标准库 CLI，VMMap 是 L1 的本机依赖。字节和计数用十进制字符串保留 uint64，空值附缺失原因。 | M1 数据契约 |
| D009 | 用户要求 M1 验收后停止，在下一会话开始 M2。 | 已执行 |
| D010 | M2 复用 M0 实测的 CDB PEB UST + UMDH + 非侵入式 `.dump /ma` + 离线 `!heap` walk 流水线，并按 `DiagSessionProfiler` 规则执行 PDB GUID+Age 严格校验与 PE 导出符号降级，未修改 `DiagSessionProfiler`、`Engine` 或 `Editor`。 | M2 验收通过 |
| D011 | M3 使用独立 Read-only `VirtualQueryEx` + `QueryWorkingSetEx` 扫描器提供精确 per-region 驻留页统计，并用统一可配置模式（`writecombine`/`private_rw`/`all_private`）的 `vad_probe.cpp` + 动态 `ret` 偏移检测替代硬编码 offset；M0–M3 结束前仍保持 Engine/Editor 零改动。 | M3 验收通过 |
| D012 | M4 在 `Engine/Inc/Framework/Common/MemoryTelemetryTypes.h` 定义纯标准库只读 DTO，RHI 统计与 backing 信息通过 `GraphicsContext` 虚接口与 `D3DContext` override 暴露以保持 `CheckRhiPublicHeaders.py` 零违规；`QueryNativeResourceBackingInfo` 过滤 `kGraphicsPSO` 并使用 `QueryInterface(IID_ID3D12Resource)` 安全转换；`MemoryDebugService` 将 `_saved_snapshots` 限制为 32 条、生命周期标记环形缓冲限制为 256 条、默认关闭 `_track_leaks`，并在 `EditorAutomationService` 暴露只读 `memory.stats` 与支持 `output_path` 文件导出的 `memory.inventory`。 | M4 验收通过 |
| D013 | M5 将精确核对（`reconcile`）与统计对照（`diff`/`growth`）严格分离：`ParseRunRef` 支持 Windows 盘符与 `<dir>:<snapshot_id>`；`AssessComparability` 区分 `comparable`/`conditional`/`incomparable` 并提供 `build_regression`、`config_ab` 与覆盖率漂移警告；`growth` 保留所有异常点/慢帧在回归中并用 `retiring_count`/`fence_pending` 与持续抬升点数区分 `release_lag` 与单点噪声异常值；`report` 统一输出 T5.5 六段式摘要与 `--runs` 非可加多样本历史摘要，不修改 Engine/Editor 源码。 | M5 验收通过 |
| D014 | M6 复用 `Test/RunBenchmark.py`（`adapter="memory"`、`GpuLock`、`FailureEvidence`、`kProtected` 哈希备份恢复）与 `Test/MemoryBenchmark.py` 执行 7 个真实 Editor 用例，`Tools/MemoryDiagnostics/analysis/baseline_store.py` 强制先过可比性门禁再判定回归并禁止覆写历史 baseline；`memory.overhead` 将目标进程与工具进程指标分开并在基线抖动超过 `max(0.1ms, 1% of off P50)` 时严格报告 `uncertain_noise_exceeds_target`；`Editor` 增量暴露 `scene.open` 只读/安全写自动化命令与 `scene_load` 标记，`SkyPass` 增加 `Mesh::s_sphere.lock()` 空指针保护，`Test/MemoryDiagnosticFixture.cpp` 设为 `EXCLUDE_FROM_ALL` 隔离故障注入与独立 oracle 验证。 | M6 验收通过 |
| D015 | M7 在 `MemoryDebugService` 增加有界、带 TTL 过期的只读遥测快照缓存（`kMemoryTelemetrySnapshotCacheCapacity=8`，默认 120s），`EditorAutomationService` 暴露 `memory.stats`/`memory.status`/`memory.snapshot`/`memory.inventory`（统一 `freshness`/`scope`/`availability`、`snapshot_id` 稳定分页、finite `max_entries`、`domain`/`owner`/`type` 过滤与受控 artifact 目录 `.json` 防穿越防覆盖校验），`memory_diag.py` 改为通过 `memory.snapshot` + 分页 `memory.inventory` 拉取，在 `AllocatorDebugPanel` 增加最小只读总览，并交付 `README.md`、`docs/agent-playbook.md`、`VALIDATION.md` 与 `test_m7_integration.py` / `Memory.AutomationTelemetry`。 | M7 验收通过 |

## Surprises & Discoveries

初始发现（用户报告）：独立冻结堆样本高覆盖；WriteCombine 复测能匹配 WDDM 事件；未完全解释的私有提交大部分不驻留。不能跨样本做精确总账。

源码初始发现：现有 MemoryDebugService 偏 Allocator 调试；普通 STL 不必然纳入统计；详细活跃分配受 Debug 覆盖限制；DiagSessionProfiler 和 Benchmark 已有身份/符号/证据契约。

M0 复算中，冻结原始堆 walk 的类别总计需要显式派生，第一次复算未通过，已修正并重跑。冻结账目与相邻 VMMap 差 73,728 字节，冻结样本内部残差为 0。持续 WDDM 样本按 VMMap 开始时刻重建，区间差异为 0。见 [M0 工具清单](m0/tool_inventory.md) 和 [采集流程](m0/capture_recipes.md)。

M1 实测 VMMap 的父区间 Commit 和 Working Set 可与汇总核对，Private 栏存在分类差异，完整性门禁只核对前两项。验收发现 Windows 重定向 stdout 默认编码会影响离线 Markdown 的机读复算，已显式设为 UTF-8 并通过复核。

M2 实测发现三项细节：1) UMDH 在模块清单之后还会再输出一次不带 PDB GUID/Age 的 `Loaded modules:` 段落，解析时不得覆盖前者；2) `cdb -xe cpr ... qd` 若使用 `stdout=PIPE`，脱离后的目标进程会继承写端句柄导致 `communicate()` 阻塞至超时，改为日志文件重定向 + `poll()` 后解决；3) M0 的 `recover_missing_stacks.py` 将 2 条无栈帧的空 UMDH control 记录（8,192 B）计为已覆盖，M2 严格要求非空栈，经 Minidump 恢复检查后诚实保留 81 块（17,796 B）缺栈在分母中。

M3 实测发现：1) CDB 调用栈格式中可执行模块名不带 `.exe` 后缀（例如 `vad_probe_fixture!ReuseVirtualAlloc`），栈帧所有者分类器需剥离扩展名并排除 CRT 启动包装函数；2) `ntdll` 与 `win32u` 系统调用 stub 的 `ret` 字节偏移可通过 PE 导出表在分析端动态核验（本机实测为 `+0x14`），避免盲目硬编码。

M4 实测发现：1) `GpuResourceRegistry` 中包含 `D3DGraphicsPipelineState`（`ID3D12PipelineState*`）且 `GpuResource` 需在访问原生资源前排除 `kGraphicsPSO` 并执行 `IUnknown::QueryInterface(IID_ID3D12Resource)`，同时将 `ConstantBuffer` 子分配标记为 `kShared` 以避免对 `GpuResourceManager` 页重复计数；2) `Editor` 自动化响应报文使用 `"data"` 字段而非 `"value"`，已在真实 `Editor.exe`（`EmptyEditor` / `Baseline3D`）+ `memory_diag.py` 联调中核实修复。

M5 实测发现：1) 对带 Windows 盘符的路径引用 `<run_dir>:<snapshot_id>` 需跳过索引 `<= 1` 的盘符冒号才能正确解析；2) 在跨级别 diff（如 L1 VMMap 对比 L2 冻结堆）时，若仅一侧存在 VMMap `os_region` 分类，不应将类别标为 `"removed"`，已改为显式返回不可用原因；3) `growth` 趋势分类中单点毛刺若无 `retiring_count`/`fence_pending` 或多点滞后抬升不应归为 `release_lag`，已在保留异常点于回归的前提下修正为 `noise_oscillation`。

M6 实测发现：1) `AllocatorAllocationSnapshot::_tag` 为 `const char*`，跨 DLL 边界需用 `std::strcmp` 比较而非指针相等；`UploadBuffer` 默认页大小为 2 MiB，大于 2 MiB 的 `AllocFrameUpload` 会进入 `LargePagePool` 而非 `PagePool`；`GpuResourceRegistry::Release` 需经过 `EndFrame()` -> `WaitForGpu()` -> `Sync(GetFenceValueGPU())` 完成退休与释放；2) 暂存 `Editor` benchmark 需同步拷贝 `Engine/Inc/Render/*.h` 供 `cbuffer.hlsli` 相对 `#include` 解析，且Surfel 用例暂存应剔除 `AiluTestProj` 根目录残留损坏的旧版 `.alasset` sprite 清单；每轮结束后回收临时 `runtime`/`project` 拷贝避免 12 轮运行耗尽磁盘（约 1.6 GB/轮）；3) `memory.overhead` 中 Debug 版 `EmptyEditor/Baseline3D` 的 `off` 重复 p50 抖动为 2.4799 ms（大于 1% 软阈值 0.2496 ms，L0 delta +0.317 ms），按契约标为 `uncertain_noise_exceeds_target` 而非放宽门限；顺带定位并修复 `SkyPass::OnRecordRenderGraph` 在首帧异步加载尚未就绪时解引用空 `Mesh::s_sphere.lock()` 的崩溃。

M7 实测发现：1) `memory_diag.py` 实际输出 `memory.json` 和 `summary.md` 直接位于 `<out>` 根目录（无 `snapshots/<id>/` 子目录），且 `reconcile --json` 的单域状态位于 `domains.<domain>.status`，冷启动集成测试已据此纠正并同步文档；2) `Editor.exe --batch` 仅接受单个通配符 `--run-tests` 过滤器且需传入 `.ailuproject` 工程文件；3) 当前 M7 验证主机未安装 `vmmap` / `cdb` / `umdh` / `llvm-pdbutil`，对应 8 项工具依赖测试按预期 `SKIPPED`，其余 37 项单元/集成测试与 C++/Editor 自动化契约全部 PASS；同时在 `test_m4_telemetry.py` / `test_m6_validation.py` 增加 `AILU_TEST_BIN_DIR` 与相对路径回退以消除非 `F:` 机器硬编码依赖。

## Validation

| Milestone | Status | Command / evidence | Notes |
|---|---|---|---|
| M0 | PASS | `F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M0_20261125/validation.json` | 2026-11-25 14:54:08 +08:00；53 项原始证据复哈希，18 份脚本副本，4 组离线复算，3 个脱敏 fixture 测试通过。 |
| M1 | PASS | `F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M1_20261125/validation.json` | 2026-11-25 15:06:42 +08:00；13 个测试通过。独立目标 PID 35784 完成 L0/L1，采集后存活。基准总量及 WriteCombine 按整数 byte 对齐 M0，两次导入的指标与文本报告等价。权限不足和缺 VMMap 返回 3，历史 PID 不符返回 2。 |
| M2 | PASS | `F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M2_20261125/validation.json` | 2026-11-25 15:31:00 +08:00；19 个单元及实机测试通过。M0 冻结堆重算对齐 Commit 1,063,698,432 B / Live 971,648,284 B / Free 55,465,648 B / Overhead 36,584,500 B 及前五模块；原生 `heap_probe.cpp` 验证 64 MiB 虚拟块、NT/LFH、realloc、地址复用、多堆、递归 inclusive 去重与 PDB 行号归因；非 UST 附加返回 3；`DiagSessionProfiler` 构建 0 错误。 |
| M3 | PASS | `F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M3_20261125/validation.json` | 2026-11-25 15:47:00 +08:00；25 个单元及实机测试通过。M0 WriteCombine（848,924,672 B + 466,026,496 B 子集）与 Private RW（23,560,192 B）100% 重算；原生 `vad_probe_fixture.cpp`（reserve/commit/WS/partial decommit/address reuse）与 `dx12_wddm_probe.cpp`（NVIDIA GTX 1050 真实 DX12 Upload/Default 资源 WDDM 归因）及 snapshot-only / 负例全数通过；Engine 未改动。 |
| M4 | PASS | `F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M4_20261125/validation.json` | 2026-11-25 17:20:00 +08:00；`CheckRhiPublicHeaders.py` 0 错误；Debug（`Engine`/`Editor`/`MemoryTelemetrySmoke`/`RhiValidation`）与 Release（`Engine`/`MemoryTelemetrySmoke`）均编译并通过（`checks=20 failures=0`）；Release 下 `detailed_tracking_available=false` 且显式返回 `reason`；`RhiValidation` (`CREATE-SCENES`/`FRAME-POOL`/`RESIZE-CHURN`) errors=0；真实 `Editor.exe` (`EmptyEditor` frame 86, 690 GPU resources, DXGI Local 502,300,672 B; `Baseline3D` frame 74, 694 GPU resources, DXGI Local 502,308,864 B) 通过 `memory_diag.py status` / `L1 capture` 与 `memory.inventory` 导出验证（0 条 D3D12 error）；`unittest discover` 全套 28 个 M1–M4 测试全部 OK。 |
| M5 | PASS | `F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M5_20261125/validation.json` | 2026-11-25 17:31:30 +08:00；`unittest discover` 全套 37 个 M1–M5 测试全部 OK（48.858s）；M1/M2/M3/M4 真实归档 `reconcile` 残差均 0 B；M0 4 组历史样本非可加汇总报告准确体现 Heap WS 主导（945.730 MiB）、WriteCombine 高提交低驻留（860.988 MiB commit / 227.121 MiB WS）及样本不可相加；M4 `EmptyEditor` vs `Baseline3D` resource diff 与 M1 vs M2 跨级 `incomparable` 降级均已验证。 |
| M6 | PASS | `F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M6_20261125/validation.json` | 2026-11-25 18:53:16 +08:00；`CheckRhiPublicHeaders.py` 0 错误；`E2eBenchmarkTests.py` 29/29 OK（0.300s）；`unittest discover` 全套 43 个 M1–M6 测试 OK（118.488s，含 F01–F10 故障注入与独立 oracle）；7 个真实 `Editor.exe` Benchmark 用例全部 PASS（`memory.editor.empty` 3x、`memory.editor.baseline3d` 3x、`memory.editor.small_scene` 3x 均保存不可变 baseline；`memory.scene_reload` 5 cycles `warmup_plateau`；`memory.resize`；`memory.idle_long` 300s/60样本/12749帧 `noise_oscillation` 且 net_delta=-47.5 MiB；`memory.overhead` `off`/`l0`/`l1`/`l2` 各 3x，off_p50=24.96ms/L0_p50=25.28ms 标为 `uncertain_noise_exceeds_target`），原受保护配置零改动。 |
| M7 | PASS | `F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M7_20261125/validation.json` | 2026-11-25 20:00:30 +08:00；`CheckRhiPublicHeaders.py` 0 错误；`build-debug`（`MemoryTelemetrySmoke`/`MemoryDiagnosticFixture`/`Editor`）编译通过；`MemoryTelemetrySmoke.exe` (`checks=22 failures=0`，含缓存上限与 TTL 过期)；`Editor.exe --batch` `Memory.AutomationTelemetry`（`passed=1`, 3 ms）与 `Automation.*`（`passed=3`, 467 ms）通过；`E2eBenchmarkTests.py` `29/29 OK`；`unittest discover` 45 项（37 PASS，8 项因当前主机缺 `cdb`/`umdh`/`llvm-*`/本地 M1-M3 归档按契约 skip）；冷启动 Agent 双场景端到端流程（VMMap 导入报告 + `MemoryDiagnosticFixture` pool diff / growth / L3 `VirtualQueryEx`）全部 PASS。 |

追加每次验证的 UTC/local time、实际运行 ID、退出码、输入版本和失败原因，不能只记录“已通过”。

## Blockers

- M0 无阻塞。历史二进制的 Git SHA、基准精确时间戳、NVIDIA 私有符号和原始 shell 编排脚本缺失，已在证据索引标明。
- M1 无阻塞。已验证的 VMMap CSV 使用英文列名。其他列名和不支持的格式会给出输入错误。

## Next Step

无阻塞；ExecPlan（M0–M7）已全部完成并移至 `Doc/exec-plans/completed/AiluEngine_MemoryDiagnostics_ExecPlan/`。后续优化候选见 `Tools/MemoryDiagnostics/VALIDATION.md` 与 `README.md` Known Follow-ups，需另立任务处理。

## Known Follow-ups

见 README；新增诊断发现需链接证据，另立任务，不进入当前实现范围。

## Outcomes

M0 已保全原始证据并离线复算基准、冻结堆、WriteCombine 和 Private RW。Engine、Editor 和项目启动配置保持原状。

M1 已交付 [CLI 快速开始](../../../../Tools/MemoryDiagnostics/README.md) 对应的 `doctor`、`status`、`capture`、`import`、`report`、v1 schema、原始证据哈希和测试。活动 L0/L1 使用独立测试进程验证。

M2 已交付 `capture/heap_capture.py`、`analysis/symbols.py`、`analysis/heap_accounting.py`、`analysis/heap_attribution.py`、`analysis/heap_pipeline.py`、`config/heap_attribution_rules.json`、CLI `run`/`top`/L2 `capture`/L2 `import`、`tests/fixtures/m2/heap_probe.cpp` 与 `tests/test_m2_heap.py`。

M3 已交付 `capture/vad_probe.cpp`、`capture/vad_capture.py`、`analysis/virtual_memory.py`、`analysis/vad_pipeline.py`、L3 `run`/`capture`/`import`/`top --domain virtual_memory`/`report`、`tests/fixtures/m3/{vad_probe_fixture.cpp,dx12_wddm_probe.cpp}` 与 `tests/test_m3_vad.py`。

M4 已交付 `Engine/Inc/Framework/Common/MemoryTelemetryTypes.h`、Engine/RHI 只读遥测采集器（Process/Allocator/DXGI/`FrameAllocator`/`UploadBuffer`/`ReadbackBufferPool`/`RenderTexturePool`/`ConstBufferPool`/`FrameResourceManager`/`GpuResourceRegistry`/`ResourceMgr`）、`MemoryDebugService` 有界缓存与生命周期标记、`AllocatorDebugPanel` 文案与按需采样修正、只读 Automation 方法（`memory.stats`/`memory.inventory`）、`Tools/MemoryDiagnostics/capture/engine_ipc.py`、`memory_diag.py` 可选联动、`Test/MemoryTelemetrySmoke.cpp` 与 `Tools/MemoryDiagnostics/tests/test_m4_telemetry.py`。

M5 已交付 `Tools/MemoryDiagnostics/analysis/{run_loader.py,comparability.py,reconcile.py,compare.py,growth.py,rules.py,report_builder.py}`、`docs/analysis_rules.md`、`memory_diag.py` 新增 `reconcile`/`diff`/`growth` 与增强 `report` 子命令、以及 `tests/test_m5_analysis.py`。

M6 已交付 `Test/MemoryDiagnosticFixture.cpp`、`Tools/MemoryDiagnostics/analysis/baseline_store.py`、`Tools/MemoryDiagnostics/tests/test_m6_validation.py`、`Test/MemoryBenchmarkCases.json`、`Test/MemoryBenchmark.py`、以及 `Test/RunBenchmark.py` / `Test/BenchmarkCases.json` 的 `adapter="memory"` 集成（含 `memory_diag.py --target-arg` 透传与 `Editor` `scene.open` / `scene_load` / `SkyPass` 空指针保护），产出不可变 baseline 与 `overhead_report.json`、`validation.json`。

M7 已交付 `MemoryDebugService` 有界 TTL 遥测快照缓存、`EditorAutomationService` 完备 `memory.stats`/`memory.status`/`memory.snapshot`/`memory.inventory`（分页/过滤/路径安全/负例）、`AutomationBatchRunner` `Memory.AutomationTelemetry` 批量测试、`AllocatorDebugPanel` 精简只读总览、`memory_diag.py` 分页 IPC 采集、`Tools/MemoryDiagnostics/README.md`、`docs/agent-playbook.md`、`VALIDATION.md`、`tests/test_m7_integration.py` 与冷启动端到端验证产物。

## Resume Protocol

按 README → 本文件 → 当前 mX 文件 → 当前 evidence index 的顺序恢复。结束前将当前状态、最近通过/失败测试、关键决策、下一步命令写回；里程碑完成后才推进 Current Milestone。
