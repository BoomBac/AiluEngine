# M5 — Comparison, Reconciliation & Diagnostic Rules

## Purpose / Scope

使诊断数据真正可用于下一次未知问题。提供确定性、可追溯的账目核对、快照 Diff、增长趋势与诊断建议；Agent 负责解读证据和选择进一步操作，不允许自动修复代码。

## Implementation

### T5.1 Snapshot identity and comparability

实现两个不同概念，不能混用：

- **精确账目核对（reconcile）**：只在同一进程实例、同一覆盖集合、同一时间边界和相同统计语义下成立。不同 collector 时间点若无法证明冻结或一致性，标为非原子/关联；不要因同一 run_id 就允许 exact。
- **统计对照（diff）**：允许不同运行/版本，用于前后比较；必须先比较 workload、build config、实际调试开关、采集模式、时间/阶段、窗口/分辨率、相机/场景 fingerprint、硬件/驱动、缓存状态、计量版本。Git SHA 不同在 build regression 中是预期的；其它变量变更需明确列出，不隐式混入回归。配置 A/B 可以显式声明允许变化的维度，并标注其它混杂因素。

兼容性结果至少有 comparable、conditional、incomparable；输出具体 mismatch 原因及受影响指标。非可比样本可以并排展示，不能自动得出精确增长或回归 PASS。原始样本未知身份需标 legacy，不默默补默认值。

### T5.2 Reconciliation

```powershell
memory_diag reconcile --run <run_dir> --snapshot <id> --domain process
memory_diag reconcile --run <run_dir> --snapshot <id> --domain heap
```

- 每个 domain 定义账本分母和互斥子集，检查集合覆盖、重复/区间重叠、单位、size 语义、sample identity；使用整数 bytes 计算。输出 sum、residual、unknown、coverage、tolerance reason 和每个证据 ID。
- 进程 Private/WS/Commit 分别核对，VMMap summary 与 region 若口径不同保留两者及差异；不把 working set、private bytes 或 GPU usage 混算。Heap accounting 遵守 M2；WDDM 分割区域遵守 M3；Engine logical 与 OS/VidMm 指标仅关联对照。
- tolerance 必须源于真实单位精度/已知采样误差；同样本 exact 的整数分区原则上无任意百分比容差。误差不能自动吞掉未知，负残差必须告警。`unknown` 不是 free 或 overhead。

### T5.3 Diff / Growth

```powershell
memory_diag diff --before <run_dir>:<snapshot_id> --after <run_dir>:<snapshot_id> --group owner --top 20
memory_diag diff --before <ref> --after <ref> --group callsite --json
memory_diag growth --run <run_dir> --metric process.private_commit --phase cycle_end
```

- Diff 按一致 metric key / 语义 key 连接，支持 domain/category/module/callsite/owner/pool/resource。输出 before/after/delta/added/removed/changed、单位、availability/coverage 差异及 raw evidence。新版本行号/RVA 变化时基于可验证的符号/路径/函数名关联，明确匹配质量；跨进程地址、句柄不能作身份。
- 区分新增/删除对象与容量变化；一个 shared backing 在单一统计域仅计算一次。不同版本的 symbol coverage 可能让 unknown 迁移到已归因项，不能误报为物理增长；展示 coverage change 和分母。
- Growth 根据 workload marker（ready/scene_loaded/unloaded/idle/cycle_end 等）对齐，每次循环相同阶段比较；至少三个有效点才估计趋势（建议重复 5–10 次以区别 warmup）；记录窗口、斜率 bytes/cycle 或 bytes/sec、端点、波动和异常点。不得通过删慢帧/高值伪造稳定；未达可比条件输出 insufficient evidence。
- 检测 repeated-run 之间的变化与 single-run 增长分开；先判断 warmup/caches、释放延迟与采样噪声。固定阈值由 case 与测量噪声校准，不把 1 MiB 或任意百分比作为所有场景的通用泄漏阈值。

### T5.4 Rule engine（简单规则，不建 DSL）

每条规则有稳定 ID/version、required metrics、可比性条件、解释、置信度、evidence、建议 CLI；缺条件返回 insufficient_data，不自动开启高开销追踪或修改配置。

| Rule ID | 观察模式 | 推荐下一步 |
|---|---|---|
| HEAP_LIVE_GROWTH | 同阶段 live bytes/count 持续增长 | L2 heap top/diff，检查 owner/lifetime；仅标疑似泄漏/无界缓存 |
| HEAP_BACKING_GROWTH | heap commit 增长、live 稳定，同口径 | heap accounting/free/overhead；区分 CRT/Allocator 驻留 |
| POOL_HIGH_WATER | used 回落而 capacity 不回落 | inventory/diff；检查缓存上限，非泄漏证明 |
| RESOURCE_GROWTH | 同语义 owner 资源逻辑容量/数量增长 | L1 resource diff；检查 pending fence 与共享 backing |
| WC_UNEXPLAINED | WriteCombine commit/WS 变化且 inventory 不足以解释 | L3 writecombine；资源稳定不代表 driver 没有其它原因 |
| CONFIG_OVERHEAD | 配置 A/B 唯一变量匹配，内存差异可复现 | 按模块进一步 L2，报告实验扰动 |
| OVER_CAPACITY | capacity 长期远高于 used，且定义可比 | capacity audit；仅记录候选，不改变上限 |
| SCENE_RELOAD_RETAINED | scene unload 完成且经过规定 fence/settle 后基线抬升 | repeat cycles / resource/heap diff |
| SYMBOL_OR_COVERAGE_GAP | 栈/符号/事件覆盖不足，unknown 大 | 检查 PDB / tracing / 采集窗口，不猜 owner |

建议有优先级，但区分实际驻留压力、私有提交压力和 GPU budget 压力；默认按用户选择指标或分别排序。非驻留未知不自动列为 P0，持续增长或系统 commit pressure 时可升级。

### T5.5 Report contract

`summary.md` 控制在约 1–3 千词以内（中文/英语按可读性调整），优先 1) 运行身份与采集条件 2) 主指标 3) Top categories/callsites/owners 4) 账目/覆盖/限制 5) 异常及下一条命令 6) 原始证据索引。完整明细用 JSON/CSV/JSONL，不将所有调用栈拼进 summary。`report` 可按 domain/top/label 重新生成，无采集副作用。诊断建议不能宣称已证明具体 bug；可给出候选源码位置与反证条件。

## Validation / Acceptance Criteria

- [x] 同样本可精确核对；跨 PID、冻结与普通 VMMap、不同 metric、重叠 parent/child、单位差异均被拒绝精确求和，残差/unknown 保留。
- [x] 可比快照新增/删除/容量变化的 diff 与 fixture oracle 一致；不同构建能做显式 regression 对照；不同采集级别/配置/工作负载被正确降级，coverage 漂移不误报为实际增长。
- [x] 至少测试线性增长、正常 warmup plateau、high-water pool、采样噪声、释放滞后、缺数据；正确给出模式、证据、建议和不足之处，不将所有增长报为 leak。
- [x] 本次历史样本可生成报告，准确反映 Heap WS 主导、WriteCombine 高提交低驻留、不同样本不可相加；Engine/driver 归因按照可用证据，不硬编码本次数字或源码名。
- [x] `report/diff/top/reconcile/growth` 离线可重复；JSON 与 Markdown 数值一致，输出证据索引及可执行的下一步命令；M1–M4 回归通过。

交付：comparison/reconcile/growth/rules 模块、CLI 子命令、规则文档及测试、历史 replay 报告、validation。
