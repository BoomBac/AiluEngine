# AiluEngine Memory Diagnostics System — ExecPlan

> 状态：M0–M7 已全部 PASS（COMPLETE）；计划版本：1.0；2026-11-25。
> 执行对象：已经完成 Editor Heap / WriteCombine / Private Data 深度归因的同一个 Agent。
> 本任务交付的是长期诊断能力，不是一次性的内存优化。先完成 M0，不要直接开始修改 Engine。

## Purpose

将本次人工/Agent 驱动的内存调查沉淀为可重复运行、可离线复算、可跨构建对比、可定位业务所有者的诊断系统。以后面对陌生场景、不同内存类型、不同构建配置时，开发者或 Agent 无需重新研究 VMMap、Heap Stack、ETW、WDDM 和符号解析流程；应能够使用统一 CLI 采集证据、判断可信度、定位主要来源，并给出下一条最有价值的调查命令。

本次 Surfel 小场景是第一个真实回归 fixture，而不是工具的特例。系统成功标准是诊断正确性、覆盖范围、可复用性与开销，不是将 2103.1 MiB 降至某一目标。

## Scope

- 外部工具：保全现有诊断脚本；封装 VMMap、Heap Stack / Heap Accounting、VirtualAlloc / VAD / WDDM 归因；采集与分析解耦；统一数据契约、CLI、日志、原始证据、报告与测试。
- 引擎观测：低频进程/Allocator/GPU/Pool 统计、按需资源清单、关键生命周期标记；结合现有 Automation 和 Benchmark。
- 离线分析：分配调用点与业务归因、合法的账目核对、跨快照 Diff、增长检测、诊断升级建议、版本化 baseline 与回归用例。
- L0/L1 可用于常规诊断；L2/L3 是独立的高扰动诊断模式，支持按需运行、失败解释及离线复算。

## Non-goals

- 不修改 Primitive/GI、ShadowMap、Shader 编译、资产缓存、Allocator、UploadBuffer、RenderGraph 的实际分配/释放策略；不关闭 CrashHandler/Tracy/PIX 等功能作为优化。配置对照仅用于实验，必须隔离并恢复。
- 不要求改写所有旧脚本、统一语言、重做 profiler、全局 hook new/delete、替换 STL allocator、引入通用事件总线、实现 GPU 驱动内存管理或创建第二套资源注册表。
- 不承诺所有驱动内存 100% 精确归因；不将非驻留内存等同于泄漏，不把不同进程或统计域数值相加；不要求继续追完本次 232.4 MiB 未归因提交量。
- 不自动修复任何诊断发现，不强制每次运行 L2/L3，不建立外部上传服务。大而全的编辑器可视化、跨平台 capture backend、全局内存预算管理属于后续项目。

## Architecture Constraints

### 分层与职责

```text
Engine / Editor                    (L0 + L1 业务语义，可选接入)
  Existing allocator / RHI / resource owners → bounded telemetry / inventory
                        ↓ 已有 Automation / 文件导出
Tools/MemoryDiagnostics            (独立进程，主要入口)
  CLI → launch/attach + collectors → raw evidence + manifest
  Offline normalize / symbolize → domain snapshots → reconcile / diff / rules
                        ↓
  summary.md + memory.json + raw/ → Agent / developer / Benchmark
```

1. 外部工具必须能够独立采集任意已授权 Windows 目标进程，无 Engine SDK 依赖；Engine inventory 是可选补充。M0–M3 禁止修改 Engine 正常运行路径。M4 后才接入引擎侧数据。
2. 复用已实测脚本和现有 `Tools/DiagSessionProfiler` 的符号校验、工具发现、缓存思路及可复用实现。允许最小提取公共函数，但不为复用而重构其 CPU 分析流程。复用 Test Benchmark 的运行/身份/工作负载契约与 Automation 入口，禁止第二套大型调度框架。
3. 诊断与内存管理解耦；只读采集、明确采集时间点和一致性等级。Engine 不持有诊断对象的资源所有权，不额外延长 native 资源生命周期，不改变 Fence/Descriptor/RenderGraph 的同步语义。
4. 指标必须携带统计域、单位、来源、样本身份及覆盖/可用状态；不同口径或不同快照仅可作关联/对照，不可伪造精确核对。缺失值为 null + reason，不可当零；整数 byte 使用精确的 uint64/等效整数表示，展示时才转 MiB（2^20）。
5. 默认低开销、有限存储、显式开启高开销功能；不得默认 attach debugger、打开全局 heap tracing、冻结进程、启用 admin 操作或改变系统配置。L2/L3 必须显式 opt-in、超时、完整清理和告知扰动。
6. 保留原始证据，输出可重复生成；不得为了通过门禁修改历史样本、删除残差或调整归因分母。匹配不上符号、区域、事件必须诚实标注。

### 推荐工具目录（允许根据 M0 实际脚本小幅调整）

```text
Tools/MemoryDiagnostics/
  README.md                    # 面向人和 Agent 的唯一操作入口
  memory_diag.py               # 建议 Python 标准库 CLI，或 M0 记录的等效入口
  capture/                     # 复用 VMMap/Heap/ETW adapter，薄包装
  analysis/                    # 归一化、归因、核对、diff、规则
  schema/                      # manifest、snapshot、comparison 版本契约
  tests/                       # 小型脱敏 fixture + 单元测试
  docs/                        # 采集口径、失败处置、Agent 操作指南
Test/                          # 复用 Benchmark runner；诊断专用 cases/fixture
TestArtifacts/MemoryDiagnostics/<run_id>/
  manifest.json
  invocation.json
  validation.json
  snapshots/<snapshot_id>/     # 该样本的 memory.json、summary.md、raw/ 或证据索引
  reports/                     # 可重算的 run summary、diff、growth
  logs/
```

不把大体积 ETL、PDB、进程 dump、完整地址/栈文件提交 Git；保留在用户指定位置，支持可复算的清单和小型脱敏测试样本。路径不能假定所有机器都是 F:。原始报告中的本地路径是 M0 输入而非工具常量。

## Baseline

### 真实基准（来自用户提供的报告，尚未由计划作者复核原始文件）

- Debug Editor，`Surfel/02_RedFloor_WhiteWall`，Tracy 按需解析，未挂调试器，63 秒。
- Private Commit 2103.1 MiB；Working Set 1358.1 MiB；VMMap 总 Commit 2488.5 MiB。
- Heap Private 955.3 / WS 945.7 MiB；WriteCombine Private 861.0 / WS 227.1 MiB；其他 Private Data Private 254.6 / WS 26.5 MiB。
- 其他项：EXE/DLL 30.6 / 89.0 MiB；Mapped File 0 / 67.9 MiB；线程栈及其他 1.6 / 1.8 MiB。报告数值存在展示舍入，原始 byte 为准。
- 独立冻结 Heap ID 1 样本：Live 926.6、Free 52.9、Overhead 34.9 MiB；模块聚合前五 Engine_d.dll 449.5、dbghelp.dll 104.1、WinPixGpuCapturer.dll 101.5、d3d12.dll 74.7、d3dcompiler_47.dll 70.0 MiB；剩余缺栈 9.4 KiB/79 块。
- 独立 WriteCombine 复测：809.6 MiB 对应 NVIDIA/WDDM 事件；192.0 MiB shadow、132.8 MiB Primitive/GI、62.6 MiB 3D texture；另有此前未归因复现 444.4 MiB 在采样时 WS=0，约 2.9 MiB 只能到驱动层。**这些数值之间的包含关系由原始证据决定，不自行求和。**
- 其他 Private Data：22.47 MiB 最大驻留块关联 NVIDIA，16.10 MiB 在队列创建时提交；基准剩余约 232.4 MiB commit/4.1 MiB WS 未逐区间归因。
- 以上样本跨运行、跨冻结时刻，不能建立一个加总的全进程账本。本次不是内存泄漏的证明。

原始证据根目录：`F:/AiluEngine/TestArtifacts/Editor_HeapStacks_20261125_01/`。

| 相对路径 | 证据 |
|---|---|
| `heap-reconcile/tracy-on-demand-63s.vmmap.csv` | 基准 VMMap |
| `heap-accounting/frozen/heap-accounting-frozen.json` | 独立冻结堆账目 |
| `heap-accounting/frozen/recovered-missing/coverage.json` | 栈覆盖情况 |
| `writecombine/vad-origin-140525/continued/region-origins.csv` | WriteCombine 区间证据 |
| `writecombine/private-rw-origin-142358/target-commit-origins.csv` | 私有读写区间证据 |

M0 由原 Agent 复核真实路径、采集命令、脚本与构建信息；计划作者仅验证了 GitHub 中现有设施，无法读取上述本机文件。若数据已迁移或缺失，记录原因并从仍可获得的证据恢复，不虚构。

## Target Outcome

开发者或 Agent 能够通过一个 CLI 完成：环境检查 → 启动 case 或附加到明确进程 → L0/L1 快照 → 自动摘要 → 按建议使用 L2/L3 → 离线 report/diff/top/reconcile/growth → 定位代码/资源 → 保存版本化证据 → 后续复算和回归。

- 任意 Windows 目标进程支持不依赖 Engine 的 L0/L1；有相应权限/工具/符号时可运行 L2/L3，否则给出明确 BLOCKED/partial 状态。
- 对已知注入问题正确区分存活分配、堆空闲、缓存高水位、虚拟内存、资源增长、证据不足；系统不会把一切增长判定为泄漏。
- 输出人可读摘要和机器可读 JSON；保留实际命令、证据引用、身份、覆盖率、限制、建议，不要求 Agent 阅读大规模 CSV/ETL。
- 可独立离线重算本次历史样本及新场景样本；兼容性与精确账目核对有测试门禁。
- 日常运行无新增无限增长的诊断缓存，不侵入核心热路径；新增高开销功能必须显式启动。

## Relevant Files

以下在 GitHub 源码中已核实存在；具体函数及当前分支差异由 M0 确认，不按旧路径盲改。

| 路径 | 用途 |
|---|---|
| `Tools/DiagSessionProfiler/README.md`, `Program.cs`, `ToolLocator.cs`, `NativeMethods.cs` | 既有 .diagsession、ETL、符号解析/缓存、LLM report 工具 |
| `Test/RunBenchmark.py`, `Test/RunBenchmark.ps1`, `Test/BenchmarkSchema.json`, `Test/BenchmarkData.py`, `Test/E2eBenchmark.py`, `Test/E2eBenchmarkCases.json`, `Test/E2eFrameCapture.h` | 既有运行与样本契约、PID 身份、case、进程内存、fixture |
| `Engine/Inc/Framework/Common/Allocator.hpp`, `Engine/Src/Framework/Common/Allocator.cpp`, `MemoryDebugTypes.h`, `MemoryDebugService.h/.cpp`（对应 Inc/Src） | Allocator stats、active allocations、snapshot、历史、调试模式覆盖限制 |
| `Editor/Src/Widgets/AllocatorDebugPanel.cpp`, `Editor/Src/Widgets/EditorLayer.cpp` | 当前分配器调试界面和采集入口 |
| `Engine/Inc/Render/GpuResource.h`, `Engine/Src/Render/GpuResource.cpp` | GpuResourceRegistry、handle/generation、既有 owner/生命周期 |
| `Engine/Inc/Render/FrameAllocator.h`, `Engine/Src/Render/FrameAllocator.cpp`, `Engine/Inc/Render/FrameResource.h`, `Engine/Src/Render/FrameResource.cpp`, `Engine/Inc/Render/ResourcePool.h`, `Engine/Src/Render/Texture.cpp` | Frame/RenderGraph/RT 池统计 |
| `Engine/Src/RHI/DX12/UploadBuffer.cpp`, `D3DContext.cpp`, `D3DTexture.cpp`, `D3DShaderCompiler.cpp` | 上传/读回池、DXGI local/non-local、后端资源；不改分配行为 |
| `Engine/Src/Render/ShadowSystem.cpp`, `Engine/Inc/Render/ShaderInterop.h`, `Engine/Inc/Render/RenderConstants.h` | 本次实际案例的候选归因目标，不在本计划优化 |
| `Editor/Inc/Automation/AutomationRegistry.h`, `Editor/Inc/Automation/AutomationService.h`, `Editor/Src/Automation/AutomationRegistry.cpp` | 现有权限、schema、主线程调度与 MCP 方法 |
| `CMakeLists.txt`, `Editor/EngineConfig.json`, `Engine/Inc/Framework/Common/EngineConfig.h` | 真实构建与运行配置，Tracy/PIX/RDC/Debug Layer 等 |

## Milestones / Gate 顺序

| 阶段 | 独立验收结果 | 实现文件 |
|---|---|---|
| M0 | 保全本次实际证据和脚本；离线重现报告中的可复算部分；记录缺失与样本身份 | [m0-preserve-evidence.md](m0-preserve-evidence.md) |
| M1 | 稳定 CLI、数据契约与 L0/L1 VMMap 采集/导入；同一原始数据可复算 | [m1-cli-schema-snapshot.md](m1-cli-schema-snapshot.md) |
| M2 | Heap Stack、符号、存活分配、堆账目与业务调用点；支持测试 fixture | [m2-heap-attribution.md](m2-heap-attribution.md) |
| M3 | VirtualAlloc/VAD/WDDM 专项归因流程及覆盖说明；精确匹配与降级 | [m3-virtual-memory-wddm.md](m3-virtual-memory-wddm.md) |
| M4 | 引擎低开销 Telemetry/Inventory、生命周期标记；无所有权变化 | [m4-engine-telemetry.md](m4-engine-telemetry.md) |
| M5 | Diff、reconcile、growth、规则建议；错误匹配和跨域求和的负例通过 | [m5-analysis-rules.md](m5-analysis-rules.md) |
| M6 | 通用故障注入、现有 Benchmark 集成、回归与开销验证 | [m6-validation-benchmark.md](m6-validation-benchmark.md) |
| M7 | 面向 Agent 的稳定入口、Automation 接入和交付文档；薄 UI 可选 | [m7-agent-integration.md](m7-agent-integration.md) |

顺序执行；每个 Milestone PASS 后才进入下一阶段。基础目标是全部 M0–M7 的 CLI/自动化/测试能力；M7 的复杂 UI 明确非门禁。若某个工具因机器环境不可用，不可擅自将整个必需能力标为 PASS；按该阶段说明保留 BLOCKED，等待用户确认范围或补齐条件。

## 全局执行规则

- 开始前阅读仓库现有 AGENTS.md/开发规则，记录 git SHA、dirty files、构建配置，保留用户已有修改；不得 reset/checkout 覆盖、清除其 artifacts 或全局环境。实验临时目录隔离，PID/创建时间匹配后才操作自己启动的进程。
- 只修改本阶段范围内的文件；已有 profiler / benchmark / Engine 行为回归必须通过。除非用户批准，不新增重依赖、不改其它模块；任何计划调整记录 Decision Log。
- C++：类/结构体/函数 PascalCase，普通变量 snake_case，成员 `_snake_case`，静态变量 `s` 前缀，常量 `kCamelCase`；160 列格式，减少无意义换行；不为本任务批量格式化旧代码。
- 测试采用真实、有限、可重复工作量，错误输出可追溯；没有实测就写 NOT_RUN/BLOCKED。每个阶段交付验证命令、退出码、原始证据和报告，不用截图代替结构化证据。
- 高权限、全局 tracing、调试器附加、冻结/挂起、关闭其他应用等必须明确授权；不得自动提升权限、终止非本任务进程或修改系统策略。`run` 仅清理自己启动的 PID、诊断 session 与临时配置。捕获失败仍需保存 manifest/log、恢复状态。
- 诊断结果含源码路径、地址、PDB、dump 等潜在敏感信息；默认本地处理，原始文件不上传或自动入库；若需要分享则明确脱敏与授权。
- Agent 不能自动修改诊断发现的业务代码；发现任何优化机会仅记录 evidence + follow-up。现有报告作为基线证据，不作为目标内存预算。
- 数据契约优先于界面和技术统一。避免为了未来 Linux/Vulkan 而设计通用插件体系；第一版 Windows/DX12，其他系统明确 unsupported。
- 所有里程碑验收以对应文档 Acceptance Criteria 为准，记录 PASS/FAIL/BLOCKED/NOT_RUN，不因为脚本退出 0 就宣称诊断成功。

## Known Follow-ups

- 本次 Primitive/GI 固定容量、ShadowSystem 预分配、DbgHelp/PIX/Shader 调试成本：仅记录为独立调查/优化任务候选。
- 其他 Private Data 的进一步归因、长期趋势可视化、全局预算、Vulkan 后端、自动 bisect：均非本期完成门禁。
- 原始脚本实际实现语言、工具版本、符号覆盖、权限需求、采集扰动尚待 M0 清点；不要假设此前所有临时脚本均通用。

## Outcomes

初始状态：仅计划完成；未执行、未修改仓库、未读取本机原始采样。每阶段的实际结果与偏离项记录在 `progress.md`。

## Resume Protocol

每次恢复或 context compaction 后，先读本 README、`progress.md`，再读 Current Milestone 对应 mX 文件；只按当前阶段 Next Step 继续。需要的数据由 evidence index 指向，不反复读取全部旧 raw 产物。若上一阶段未 PASS，不得开始下一阶段；先重跑失败门禁或处理 Blocker。每次停止前更新 progress 的命令、证据、结果、剩余任务和下一条可执行命令。
