# M2 — Heap Stack Attribution & Accounting

## Purpose / Scope

将原 Agent 已经验证的 Heap 抓栈、冻结堆账目和缺栈恢复方法转为可复用 L2 流程，回答“哪些当前存活的内存由哪个业务调用点分配”“Heap commit 中有多少是存活块、空闲、开销和未知”。不改变 Allocator 或业务内存分配。

## Implementation

### T2.1 Heap Capture Backend

复用 M0 成功 recipe，而不是指定未经验证的 UMDH/ETW/WinDbg 替代方案。支持两种独立模式：

```powershell
memory_diag run --case <case_id> --level 2 --target heap --out <run_dir>
memory_diag import --manifest <legacy_manifest> --input <existing_heap_artifacts> --out <run_dir>
memory_diag top --run <run_dir> --snapshot <id> --domain heap --group callsite --limit 30
```

`memory_diag` 为 M1 实际 CLI 的简写。

- 若 tracking 必须在进程启动前开启，通过 owned launch runner 启动新进程；不要为当前未跟踪进程承诺完整历史。Attach 模式明确只能得到哪些 live/trace-window 数据。记录 tracing/stack database/debugger/冻结等扰动、lost events、overflow、start/end、PID 和模块加载映射。
- 处理分配/释放/重分配/地址重用/线程切换；allocation identity 至少结合 run/process/heap/address 与有效 lifetime/generation。事件顺序与时间范围不明时保留歧义；不能以事件累计 Alloc bytes 当作 live bytes。若冻结 walker 已提供 live block 事实，则用它作为存活集合，调用栈 trace 只作连接。
- 冻结只用于显式 L2/L3 深度命令、经授权，设置 watchdog/最大冻结时长并保证 finally 恢复，避免在冻结过程中调用需要目标线程/Loader lock 的服务；工具失败不能留下冻结目标。进程退出不尝试误恢复新 PID；记录成功恢复或失败。不要依赖全局永久配置。
- 缺栈恢复沿用原方法，记录原始未覆盖数量、恢复方法、匹配条件、恢复后覆盖率；不可凭地址相同跨进程补栈。保持 `unknown` 集合。

### T2.2 Symbolization

优先复用 `Tools/DiagSessionProfiler` 已有 PDB GUID+age 校验、模块身份、缓存和离线符号工具；避免引入第二套长期不一致的符号规则。可薄包装现有 exe 或最小提取共享逻辑，旧 CPU 诊断回归测试必须通过。

- 以采样时的 module load base、image size、timestamp/CodeView GUID+age 为准，将 IP 解析为模块 + RVA；缓存按模块身份、RVA、resolver version，而非裸绝对地址/当前 DLL 名称。
- 符号分层：精确 PDB→合法 export/public symbol→module+offset→unknown。PDB 不匹配必须拒绝，不默默使用新构建；支持 offline/no-network 和指定本地 cache。原始地址、完整 stack、inline frames（如工具支持）、源路径/行、匹配状态都可追溯。
- 符号解析在进程外运行；不要求 target 提前初始化 DbgHelp。原始符号与展示用折叠名分离；不要因模板简写合并不同业务调用点。

### T2.3 Live Allocation 聚合与业务归因

定义 allocation record（精确整数）：run、snapshot、heap id、address/generation、requested/actual size（可用时）、stack_id、evidence、attribution status。输出按 module、allocator/callsite、subsystem/owner、size bin、allocation count 聚合；TopN 默认只读摘要。每一张表的 denominator 为同一 live allocation 集合，inclusive 与 exclusive 分开。

- `module` 归因规则明确，例如跳过明确的 allocator/CRT wrapper 后选择第一个责任帧；同时保留原始分配模块和完整调用链，避免将调用引擎的 d3d12/PIX 等简单归为 Engine。
- `callsite` 选择最靠近分配的业务帧，使用 module + function/source location（原始帧/RVA 可回溯）；未找到责任帧归 unknown 或 third_party。维护小型、可配置的 wrapper/subsystem mapping（Asset、Shader、Allocator、Renderer/RHI、UI、Scene 等），不硬编码 Surfel 场景。不同 owner 可分别统计，不对 inclusive totals 做加法。
- `coverage` 报告：按 live bytes、block count 分别统计有栈、成功符号、业务归因、未知；显示符号质量和 top unknown。缺栈 block 不能从分母删除。无法识别某模块所有者不代表泄漏。

### T2.4 Heap Accounting

同一进程、同一 Heap ID、同一冻结或有明确对齐证据的样本才允许精确账目：

```
heap_backing_commit = live_block_bytes + free_committed_bytes + accounting_overhead_bytes + residual_bytes
```

公式中的每个项须使用同样本互斥范围和一致 size 语义。原始 walker 的 block size 若含 header/alignment，则区分用户 payload 与 actual block、不要再次重复加 header。reserved-but-uncommitted 不进入 commit 账本。segment/LFH/大块/不同 heap 支持范围、walker 无法枚举区域及误差要报告，负残差/重复地址是异常证据不是强制归零。普通非冻结 VMMap 与冻结 heap report 不能直接要求等式成立。

输出 `heap_accounting.json`、`coverage.json`、`heap_top.json/csv`（或等效命名），summary 包含 Top 20、残差/分母、样本身份、采集扰动、下步建议。Raw 与派生文件分离，支持 `report/top` 离线复算。

## Validation / Acceptance Criteria

- [ ] M0 冻结 Heap 样本独立复算，Live/Free/Overhead、Top module、缺栈数与原始证据一致或有明确更正；不与 63s VMMap 求精确等式。
- [ ] 独立小型 native fixture（可先用临时测试程序，M6 固化）分配 64 MiB 保持存活并分配/释放另一块，准确识别存活与已释放，测试 realloc/address reuse；在捕获能力支持的情况下定位到匹配 PDB 的函数/行。
- [ ] 对 fixture 的已知主要分配，业务调用点正确且能从报告回溯 raw 栈，未知栈仍计入分母；测试不同栈责任帧、重复/递归 inclusive 去重及多 heap。
- [ ] 错误 PDB、未知模块、采样开始晚、事件丢失、缺栈、不同 PID/时间、reserved 区域、负残差等测试拒绝不实精确结论。
- [ ] 真实抓取和离线重算两条路径均通过；冻结/追踪退出/超时能恢复目标及会话，验证无遗留；需权限的测试缺条件则 BLOCKED 而非 PASS。
- [ ] DiagSessionProfiler 原有符号/CPU 解析测试未被破坏（如有修改共享代码）；正常 Engine 路径无修改。

交付：Heap backend、symbol adapter、归因与账目、fixture tests、可执行 recipe、真实/历史证据、validation。不要在本阶段优化 449.5 MiB 的 Engine Heap。
