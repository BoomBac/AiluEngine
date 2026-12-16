# M0 — Baseline & Contract Audit

## Purpose / Scope

在修改生产代码之前固定任务基线与测量契约。复用现有性能设施，尽量不新增构建或采样。此次不建立新的 ECS 性能测试框架，不执行全套 baseline。

## Baseline / Relevant Files

阅读 `Test/PerformanceTesting.md`、`Test/BenchmarkUsage.md`、`Test/BenchmarkCases.json`、`Test/E2eBenchmarkCases.json`、`Test/CompareBenchmark.py`，以及前次交接包的 `AGENT_HANDOFF.md`、`summary.json`、`raw_metrics/`。确认 `BenchmarkUsage.md` 中 Debug correctness golden、隔离 `benchmark` preset 和 hidden window 契约。现有正式 renderer case 是 serial worker / graphics jobs off，704×384，hidden window；与生产并行 896×512 的补充结果严格分开。

## Step 1 — 锁定 A/B workload

默认只跑下表 8 个正式用例；同一 case + size 算一个 cohort。括号内是 `summary.json` 中各独立进程 P50 的中位数，单位 ms，仅供寻找和复核旧基线（不是已经通过 M0 的测量证据）。

| Case | Size / mode | 旧 CPU Frame Wall 或 CPU Work P50 | 用途 |
|---|---|---:|---|
| `cpu.transform.flat` | 10,000 / statistics ON | 0.4580 | 中规模 Transform |
| `cpu.transform.flat` | 100,000 / statistics ON | 15.6839 | 大规模 Transform |
| `cpu.transform.hierarchy` | 100,000 / statistics ON | 21.8829 | 层级访问 |
| `render.cpu.prepare.4k` | 4K / 0% visible | 2.8773 | 小中规模对照 |
| `render.cpu.prepare.16k` | 16K / 0% visible | 27.7501 | 主要性能目标 |
| `render.cpu.prepare.64k` | 64K / 0% visible | 186.2035 | 规模扩展性 |
| `render.cpu.prepare_dirty.10` | 16K / 10% dirty | 43.7496 | 动态场景 |
| `render.cpu.culling.16k.50` | 16K / 50% visible | 28.9807 | 非空绘制及真实 View 访问 |

额外的 `render.cpu.prepare_dirty.0` 或 `prepare_dirty.100` 不是本轮必跑。不要拿 prepare.16k 与 dirty.10 当作严格的单变量 dirty 比较；两者只分别做同 case A/B。若本地 case 已被移除或 fixture 发生变化，记录并在改代码前确定等价替代/新 A，不能在 M2 临时更换。不要使用 1K 旧报告的重复 cohort 歧义或 submission.* 旧 oracle INVALID 数据作为本轮正式基准。

Renderer CPU 的关键原始字段：`cpu_frame_wall_ms`、`cpu_main_work_ms`、`cpu_render_frontend_ms`、`frame_interval_ms`；其余可获得的子项和 workload counters 作为诊断与正确性。CPU Transform 用 `cpu_work_wall_ms`，按实际完成工作量计算单位成本。不要将不同计时 scope 相加。

## Step 2 — 复用原始基线或补测

1. 记录实际 `git rev-parse HEAD`、`git status --short`、用户已有 diff（只读，不清理），编译器/SDK、CPU/GPU/驱动、电源/频率观测、构建 cache、目标 exe/Engine 哈希。优先定位 `TestArtifacts/PerformanceBaseline_20261212_1045/` 或本地留存的正式冻结 JSON。
2. 逐 case 核对 3 个独立 Release repeat 的 `run.json`、`validation.json`、`summary.json`、workload fingerprint、fixture/Shader hash、采样配置、窗口/线程配置、实际硬件与编译选项、测试工具版本。历史记录 SHA 相同并不充分：旧 checkout 带 dirty 改动，需通过本地原始记录或保存的源码身份/构建证明确认生产基线一致。不能仅凭旧报告表格或旧 exe 路径断定可比。
3. 检查旧冻结基准（若存在）与原始 repeat 一致。历史 handoff 内只有冻结引用，无配套 72x ZIP 本体。若原始数据完备，按当前 `CompareBenchmark.py freeze/import` 流程重新冻结到新任务目录；不覆盖旧文件。
4. 若原始 A 与当前生产代码或测量契约不一致、缺少可比证据/必跑 case，就在**实施前**仅补测必要 case。优先复用匹配本地 Debug/Release 构建产物、golden 和 fixture。不可将不同基线 revision 的 case 拼成一个未经说明的同版本 A；如果发现实际 baseline 版本不同，受影响的用例需统一至真实修改前状态。
5. 只有 runner 对 A/B 的比较契约允许且原始身份明确时才视为可比。代码改动当然会改变最终生产二进制 SHA；不得因此伪造相同 SHA，也不能以 code SHA 必须相同为由绕过比较器。每组内部应是同一构建，跨组允许本任务的生产代码差异，其他影响工作量的因素固定。

### 命令模板（实际路径/参数以本地文档和 runner help 为准）

```powershell
$task = '<absolute>/TestArtifacts/EcsAccess_<timestamp>'
$env:AILU_BENCHMARK_ROOT = '<isolated compatible A root>'
# 只有缺失/不匹配时 configure/build，已有产物可复用则跳过。
cmake --preset benchmark
cmake --build --preset build-benchmark --target CpuWorkloadBenchmark EditorTestHarness

python -B Test/RunBenchmark.py --case cpu.transform.flat --size 100000 `
  --executable '<benchmark-root>/artifacts/out/test/bin/x64/release/CpuWorkloadBenchmark.exe' `
  --build-directory '<benchmark-root>/build' --output-root "$task/A" --warmup-frames 120 --sample-frames 120 --repeats 3

# 按现有 CREATE-SCENES、对应 Debug reference 工作流准备同一 fixture（先用已通过且匹配的产物）。
python -B Test/RunBenchmark.py --case render.cpu.prepare.16k `
  --executable '<benchmark-root>/artifacts/out/editor/bin/x64/release/EditorTestHarness.exe' `
  --build-directory '<benchmark-root>/build' --fixture-root '<same-case-fixture-root>' `
  --golden-reference '<matching-debug-repeat>/summary.json' --output-root "$task/A" `
  --warmup-frames 120 --sample-frames 300 --repeats 3 --background
```

正式测量关闭 Tracy、Engine Profiler、D3D Debug Layer、PIX Marker、VSync/帧率限制；CPU 微基准 Statistics ON（不是重型 Profiler 开关），保持历史 `workers` 及 runner 配置。正式 renderer E2E 每 case 120 warmup / 300 sample × 3；CPU 120 / 120 × 3。现有 CPU idle preflight、实验互斥、golden、原始日志保留；不并发编译，不改系统电源/affinity，不终止其他用户进程。不要为了速度降低正式采样规格。

## Step 3 — 最小源码审计（不编译）

用 `rg` 搜索以下符号，记录在 `progress.md` 或 task 内短清单：

- `GetAliveEntityByIndex`、`IsAlive`、`MakeEntity`、`_entity_generations`、`_free_indices`、`_disabled_components`、`_entity_signatures`；查所有 copy/move/assign/equality、destroy/deferred destroy、batch、序列化和运行时查询。
- `GetComponentMgr`、`GetIndex`、`GetComponentPtr`、`MoveToFirst/Last`、`Move`、mutable `View()`/`EntityView()`；审查通过可写容器绕过结构版本的 resize/erase/sort/swap/clear/reserve（仅容量变化不使索引失效，但会使指针失效），以及直接 ComponentManager API 的调用者。
- `TouchHierarchy`、`CHierarchy` 的 `_parent` / sibling 字段写入、Generic CopyComponent、`System::_entities` 的成员变化、`TransformSystem::Clone`。确认 Update Plan 需要的所有失效来源和有效的结构写入边界。
- Scene/renderer 的组件查询频率与过滤语义，列出本次明确迁移点，不启动大范围 API 改名。
- 确认现有 smoke target 及 RhiValidation/Editor Debug golden 所需最小构建目标；若现有测试无法覆盖 stale Entity/Sparse/Move/Clone，则 M1 加一个紧凑 ECS smoke（非新性能平台）。

## Architecture Constraints

M0 不改生产代码，不在数据缺失时使用推测值，不放宽 runner。测试基础设施确有阻塞时，记录原因；必要且仅针对兼容性的修改须与用户已有授权/当前任务规则相符，并保证 A/B 测量契约一致。不改变真实负载。

## Acceptance Criteria / Validation

- [ ] `A-manifest`（可为 markdown/json）包含上述 8 个选定 case、实际路径、配置、重复数、验证状态、比较器身份、是否复用及理由。
- [ ] A 组每个必跑 case 有合法正式结果和可追溯原始证据；不可比的旧数据已在实施前补齐。无法补齐为 BLOCKED，不进入 M1。
- [ ] 已记录本地起始 diff、工具/配置与所有关键生命周期/结构变更调用点，锁定本任务范围。
- [ ] 将 M0 标记 PASSED，并在 `progress.md` 记录实际编译次数和下一步。只有此时才允许实施 M1。

## Outcomes / Resume Protocol

本阶段只产出 A 基线、简短审计清单和已确定的验证目标。恢复时直接检查已有 A-manifest 和 PASS 证据，禁止重复运行已匹配的 case。
