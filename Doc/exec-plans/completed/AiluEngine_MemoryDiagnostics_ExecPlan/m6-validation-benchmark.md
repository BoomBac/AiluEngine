# M6 — Fault Injection, Benchmark & Regression

## Purpose / Scope

证明诊断系统适用于未知问题，而非针对本次 Surfel 运行编写的脚本。复用现有 Test Benchmark、case/version/manifest/runner、图像或功能 oracle，建立隔离故障 fixture、长期低开销基准与回归规则。不开启生产运行中的故障注入，不设本期内存下降 KPI。

## Implementation

### T6.1 通用诊断 Fixture

新增小型独立 native test target（或复用既有最小 RHI test harness）与受控 CLI 参数。故障注入仅编译/运行在 test fixture，不在正常 Editor 安装常驻 hook。每种注入有明确 allocation id、实际 payload/expected bytes、phase marker、生命周期、清理、oracle；触页与未触页测试分开；允许合理的 CRT header/对齐差异但要测量并解释。

| Fixture | 真实操作 / oracle | 期望诊断 |
|---|---|---|
| F01 Heap retain/free | 64 MiB 普通分配保持存活，另一块释放；精确 payload，清理后验证 | L2 定位业务分配函数；live vs freed 正确 |
| F02 Allocator tag | 32 MiB 自定义分配，指定 Tag，释放前后查询 | Engine allocator requested 与 Tag；普通 Heap/Allocator 不双计数 |
| F03 Virtual reserve/commit | 128 MiB commit，并单独 reserve/partial commit，部分触页 | VMMap/region 区分 reserve/commit/WS；L3 origin |
| F04 Upload/Resource | 已知尺寸的 DX12 buffer/texture（必要时 upload/readback），等待并释放 | Inventory logical/descriptor 正确；WDDM 仅按可得证据关联；不要求固定 OS WS 增量 |
| F05 Frame high-water | FrameAllocator 扩容、Reset、Used 回落，容量驻留 | pool high-water 分类，不误报泄漏 |
| F06 Retain per cycle | 每周期刻意保留固定 payload，5–10 次；最终清理 | growth/diff 定位持续增长、斜率与已知 payload 相符 |
| F07 Bounded cache | warmup 创建缓存，后续重复操作稳定 | plateau，不能报持续泄漏 |
| F08 Bad PDB | 同名不同 GUID/Age 的测试符号 | 拒绝错误符号，不伪造源码行 |
| F09 Invalid comparison | 不同 PID/时间/模式/统计域、部分证据 | 禁止 exact 和无条件回归判断 |
| F10 Collection failures | missing tool、permission、timeout、truncated output、trace lost | 明确 partial/blocked/fail；清理本任务会话/进程 |

注入 fixture 不能让 analyzer 读取 oracle 并直接产出预期结论；oracle 只用于独立验证输出。故障注入与真实引擎运行报告分目录；保存真实 raw/artifact hash。测试用例不依赖特定 PID、绝对路径或显卡容量。

### T6.2 复用 Benchmark runner

优先在 `Test/RunBenchmark.py` / `BenchmarkCases.json` / `BenchmarkSchema.json` / `Test/E2eBenchmark*` 的既有接口上增加最小 adapter/case 配置，或用独立 wrapper 调用它的已验证 launcher 和 manifest helper。禁止复制一套完整场景/构建/清理逻辑；不改变现有 CPU/GPU baseline 语义。若现有 runner 不能直接容纳长期内存 phase，记录差异，增加小型 memory-specific adapter。

建议 case（按独立可复现资源确定具体场景 ID）：

| Case ID | 阶段 | 第一版门禁 |
|---|---|---|
| memory.editor.empty | ready → steady | 必须 |
| memory.editor.small_scene | 本次 Surfel 真实小场景，保持功能与画面 | 必须 |
| memory.scene_reload | 载入→稳定→卸载→fence/settle，重复 5–10 次 | 必须 |
| memory.resize | 固定分辨率序列与回到原尺寸 | 必须 |
| memory.idle_long | 固定配置长时间运行；建议 smoke 5min，完整 30–60min 可选 | 5min smoke 必须 |
| memory.editor.large_scene | 已有确定性较大场景；无现成 fixture 时记录待扩展 | 后续扩展 |
| memory.play_stop | 重复 Play/Stop | 后续扩展 |
| memory.shader_reload / memory.asset_import | 固定资产/固定编译配置与缓存策略 | 后续扩展 |

每个 case 指定 version、scene/workload fingerprint、window size、camera count、feature toggles、warmup/ready 事件、采样 phase、固定循环数、settle 的定义与 timeout、cold/warm cache、实际配置与功能 oracle。测试配置不污染真实项目，备份及恢复文件 hash；不将改变分辨率/场景/功能用于获得更低内存。对复测本次可保留 63s checkpoint，但同时记录 ready/编译完成与 frame count；不要仅用 sleep 推断完成。配置 A/B 默认每个独立进程，记录 actual flags 和 module loads。

### T6.3 Regression / baseline store

- 常规 case 默认 L0/L1，独立 repeat 建议 3 次及中位数、范围；L2/L3 只用于专项或 regression 后人工/Agent 显式升级。不要把重度采样值作为常规 release baseline。
- 每个 baseline 是 immutable 记录，包含 build SHA/hash、case version、collection profile、config、hardware/driver、artifact refs、样本数和采样条件；新版本生成新 baseline，不覆盖旧证据。历史缺字段只能标 legacy。
- 回归规则应先检查 compatibility，再报告 stable/regressed/improved/insufficient_data；阈值采用 case-specific 绝对+相对门限并结合独立重复波动。没有可靠 baseline 或统计波动时仅输出趋势，不自动判 FAIL；阈值建立过程和批准记录公开，禁止为通过当前运行修改 baseline。
- `TestArtifacts` 中保留小型 summary/manifest；大 raw 依据用户配置保留，不自动删除历史。CI 可跑解析/fixture smoke；原生 GPU/管理员测试在有能力的工作站执行，明确 SKIPPED/BLOCKED。

### T6.4 诊断自身开销验收

在同一构建/scene/配置对比 diagnostics off、L0、L1 on-demand、L2/L3 独立运行。记录 CPU frame time、GPU frame time（可得时）、WS/private commit、诊断工具自身内存、采集耗时、raw 文件大小、tracking event loss。测量不少于 3 次同条件独立运行，基于现有 Benchmark 口径；报告中将目标进程和工具进程分开。

硬约束：L0 不做全量遍历/符号化、历史有固定容量、常态不运行 ETW/调试器/冻结；关闭后不继续采集；长期运行的诊断自身内存无无界增长。建议软目标：L0 1Hz 下中位帧耗增量 ≤ max(0.1ms, baseline P50 的 1%)，若测量波动超过目标则记录不确定并请开发者确认，不自行放宽门限；L1/L2/L3 明确记录扰动而不作为生产 baseline。M6 报告所有实际结果，若 L0 明确高开销或增长须修复诊断实现后才通过。

## Validation / Acceptance Criteria

- [x] F01–F10 对应 oracle 通过，支持条件不足的原生测试明确 BLOCKED；不以 mock 替代必需的真实 Windows/DX12 验证。
- [x] 必须 case 在本机真实 Editor 运行通过，原始数据/阶段标记/配置/功能 oracle/清理证据完整；至少两类与 Surfel 不同的工作负载证明通用性。
- [x] 通过独立故障注入或历史 diff 检测已知 regression，正常 plateau 不误报；更改 case/config/collection 使比较 invalid/conditional；旧 baseline 不被修改。
- [x] L0 有限内存及低开销实测、L1 按需、L2/L3 高扰动标识；Test benchmark 既有用例回归，原用户项目/进程和配置得到保护。
- [x] 一条命令能执行指定 case、保存证据、分析报告和适用的 regression 状态；工具缺失/失败状态明确。

交付：fixture、测试/runner adapter、case 文件、baseline 策略、实测 overhead/benchmark 报告、validation。引擎内存变大或变小本身不是本里程碑成败标准。
