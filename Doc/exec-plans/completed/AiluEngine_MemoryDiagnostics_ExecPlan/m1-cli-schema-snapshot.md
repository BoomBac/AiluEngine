# M1 — CLI, Schema & L0/L1 Snapshot

## Purpose / Scope

将 M0 中已成功的普通采集与分析流程包装为稳定 CLI，建立后续所有阶段共用的最小数据契约。此阶段无需 Engine 修改、Heap tracing 或 GPU 深度跟踪。

## Architecture Constraints

复用原语言和工具；建议以 Python 标准库提供一个主入口，调用现有可执行文件/脚本，不强制 C# 或 Python 重写。若选择其它入口，在 README/Decision Log 明确实际接口；以下命令为目标契约。不得把独立历史分析依赖于 Editor 或外部网络。

## Implementation

### T1.1 CLI 和采集层

```powershell
python Tools/MemoryDiagnostics/memory_diag.py doctor --json
python Tools/MemoryDiagnostics/memory_diag.py status --pid 12345 --json
python Tools/MemoryDiagnostics/memory_diag.py capture --pid 12345 --level 1 --label scene_loaded --out <run_dir>
python Tools/MemoryDiagnostics/memory_diag.py import --manifest <historical_manifest> --input <raw_file_or_dir> --out <run_dir>
python Tools/MemoryDiagnostics/memory_diag.py report --run <run_dir> --top 20
```

- `doctor` 探测 OS/arch、VMMap、Windows SDK/WPT、DbgHelp/LLVM 工具、Python/.NET（实际使用时）、符号路径、权限和输出目录；打印版本与路径，禁止静默安装、下载符号或升权。L2/L3 工具缺失不阻塞 L0/L1。
- `status` 采集进程 PID/创建时间、exe、PrivateUsage、WorkingSetSize、峰值（仅可获得时）、采样时间；可复用现有 Win32/PowerShell 接口。`capture --level 0` 可保存此采样，L1 加 VMMap CLI（M0 已验证格式），保留 CSV/MMP 等原始产物；可选连续采样 `--interval-ms --duration-sec`，有限时长和输出。
- 路径、工具 override、PID、timeout 均显式；PID 绑定进程创建时间，退出/复用或权限不足标记失败。对 GUI 工具等待实际产物完整，不以进程返回码为唯一成功证据；检查空文件、截断、EULA、timeout；只清理自身启动的子进程，不终止 attached Editor。
- `import` 支持历史数据和测试 fixture，保留来源，不伪造 PID/时间；`report` 仅用已有输入，绝不触发新抓取；输出路径与执行状态可通过 JSON 或稳定机器可读 stdout 获得，诊断日志走 stderr/log。

### T1.2 Manifest / Snapshot 数据契约

定义 schema_version=1；用现有 Benchmark schema 的组织方式复用身份/硬件/配置语义，但不修改其 v1 现有消费者。最少字段（字段名允许 M1 冻结前小幅调整，缺失值必须解释）：

```json
{
  "schema_version": 1,
  "run_id": "editor-20261125-a",
  "snapshot_id": "s003",
  "process": {"pid": 12345, "creation_time_utc": "<actual>", "exe_path": "<actual>", "exe_sha256": "<actual>"},
  "build": {"git_sha": "<actual>", "dirty": [], "configuration": "Debug", "modules": []},
  "workload": {"case_id": "editor.surfel_small", "case_version": 1, "scene_fingerprint": "<actual>"},
  "collection": {"level": 1, "mode": "live", "start_utc": "<actual>", "end_utc": "<actual>", "frame_id": null, "consistency": "non_atomic", "instrumentation": []},
  "metrics": [
    {"id": "process.private_commit", "domain": "process", "metric": "private_commit", "unit": "bytes", "value": 0,
     "availability": "available", "source": "vmmap", "evidence_id": "ev001", "confidence": "exact"}
  ]
}
```

示例值只说明结构，实际记录不能用 0、`<actual>` 代替未知。`manifest` 记录 run/命令、工具版本、实际配置、驱动/OS、workload、raw artifact hash 和证据索引；`snapshot` 记录 process/run 身份和实际采样窗口；`metrics` 及 domain-specific tables 各自记录来源、scope、父集合和是否可加总。数据分类：`os_process`、`os_region`、`heap`、`engine_allocator`、`engine_pool`、`engine_resource`、`dxgi`、`wddm`，不要用一个总 `bytes` 覆盖所有语义。单位 bytes/count/seconds 分开；状态 available/unavailable/partial；置信 exact/correlated/inferred/unknown；一致性 atomic/frozen/non_atomic/trace_window 或有证据的等效枚举。

- `evidence_id` 能定位原始文件、行/事件/范围；保留地址为精确整数或规范 hex string。不能使用浮点存储指针、size、fence 等 uint64；跨语言 JSON 解析也不能丢精度。
- 原始文件不覆盖；分析输出可重算、排序稳定；manifest 指明 parser/schema version，保留原字段与未知分类。`memory.json` 是可机读摘要和详细表索引，大型 raw 明细允许独立 CSV/JSONL，避免单个文件和 LLM context 无上限。

### T1.3 VMMap Normalization

- 根据 M0 实际 CSV 格式识别 summary/detail sections，兼容 BOM/编码、列名、单位、千分符/引号、空字段、不同 VMMap 版本；未知格式明确失败，不猜测。
- 保持 `Size/Commit/Private/Total WS/Private WS/Shareable WS` 等真实语义；优先取 summary 作为总数。若按 region 聚合，处理父/子区域、free/reserved、保护属性、重复范围、分配基址，防止双计数。
- 分类 Heap、Private Data（WriteCombine/其他仅在证据支持时拆分）、Image、Mapped File、Stack、Other/Unknown。保护属性可能在一个区域内变化；严格依据原始 region 粒度。保留原始类型与地址范围；不能将所有 WriteCombine 标为 Upload。
- `summary.md` 输出 Top categories、总量、占比的准确分母、工作集 vs commit、采样限制、可用的后续命令；无数据的字段明确 unavailable。

### T1.4 进程身份、证据和运行生命周期

分离 `capture`、`normalize`、`report`，支持无 Windows 的 fixture 解析测试；捕获流程 atomic write/临时路径→校验→发布，失败仍有 invocation、log、validation。工具退出状态至少区分 success、invalid argument/input、blocked dependency/permission、capture/parse failure；部分结果在 manifest 中标识，不得伪装完整 PASS。

## Validation / Acceptance Criteria

- [ ] `doctor` 在依赖齐全和缺失时返回可操作原因；L0 在 VMMap 缺失时仍可运行；无权限时不自动升权。
- [ ] 新的 Editor/独立测试进程 L0/L1 真实采集成功；检查文件非空、进程身份正确；捕获后 attached 进程仍然存活。
- [ ] M0 基准 VMMap 离线 import 重算：与原始同分母表对齐，原始数据无改动；不支持的 CSV 格式、缺列、重复区域、舍入、BOM 等有单测。
- [ ] 同样 raw 重跑 report 的规范化数据和核心摘要等价（允许生成时间差异），离线运行无网络；保留每个结果的 evidence 引用。
- [ ] Schema 正/负例：缺失不等于零、uint64/地址无精度损失、跨 run/快照无法被标成同样本、旧数据缺 identity 被标 legacy/partial。
- [ ] 超时、PID 不匹配/复用、空输出、路径含空格、工具失败清理测试；不遗留子进程或改变原配置。

交付：稳定 CLI、schema、解析器、tests、README 快速开始、实际运行 artifacts、M1 validation。此时不新增 Heap 或 GPU backend。
