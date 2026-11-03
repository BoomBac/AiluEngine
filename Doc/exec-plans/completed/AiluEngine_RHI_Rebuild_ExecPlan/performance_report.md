# RHI最终M15性能实测 — 2026-11-03

采样与独立审查：**PASS**；原M0冻结性能比较：**FAIL**。本轮仅测量，没有性能优化或生产代码变更。D036延期不改写实测FAIL。

## 环境与口径

- Ryzen 9 7950X / RTX5070 / driver32.0.16.1742 / Windows11 10.0.26220 / 约32GiB RAM；与M0保存的OS/GPU/驱动相同。
- Debug，Profiler ON，单线程渲染，Graphics Jobs OFF，运行时DebugLayer请求开启；GBV/Pix/RenderDoc捕获未开启。Engine/Editor复用M15已验收版本。测试EXE因独占捕获冲突作两文件最小修复；Debug默认/显式RhiValidation target构建通过，Compute ON与Resize OFF小样本通过。
- Engine SHA256：`A0EEAFD34C54A23D2414CEA6CB050ECA468F9AF384E4DC3EFA30BBE0F11E9054`。
- Editor SHA256：`8F09E761E467F2C7B8B7945B99CACB8FD46DA1551F62D885D6CCE40B5F8BEEF2`；RhiValidation：`1EB585E8E4C90CD147339A27A64F3A6EA196DD1CC5D40C286B6555CD3A943836`。
- 每组3次统计ON加1次OFF，按空/3D/Compute/Resize及01/02/03/off固定顺序串行。每轮有效120帧，Editor预热120帧，Compute/Resize预热30帧。固定相同二进制、Editor缓存种子、M0布局、相机及fixture。
- 比较量为三轮各自p50的中位数（内存及计数严格沿用冻结JSON的scope）；上限为M0最大值加M0极差。阈值和oracle未修改。
- GPU queue elapsed包含队列空闲及Present，不是GPU busy或普通Editor FPS；CPU帧不包括末尾timestamp读回Fence等待及黄金图捕获。
- Descriptor CPU计时包含缓存查询/Retain和Reserve/Copy，外层锁等待不在该指标内。
- 未关闭用户后台程序、未调整电源/驱动，OS文件缓存及温度未受控。固定顺序、3次重复和1次OFF不能提供统计显著性或单独归因。

## 主要结果

单位ms；M0及当前值均为各轮p50中位数。完整p95/最大值及每次数据见performance-analysis和comparison JSON。

|场景|CPU M0 → 当前|CPU上限|GPU队列 M0 → 当前|GPU队列上限|Descriptor 当前 / 上限|
|---|---:|---:|---:|---:|---:|
|空Editor|16.2393 → 14.5457|17.3963|16.5226 → 14.7094|17.8184|0.12850 / 0.08825|
|9 Cube|18.0660 → 15.9056|18.7413|18.3606 → 16.0932|18.9799|0.13595 / 0.09000|
|65-pass Compute|21.6501 → 18.5344|28.2721|21.9085 → 18.6612|28.3863|0.04450 / 0.05130|
|Resize/Churn|35.3522 → 20.3571|43.3303|35.7005 → 20.4744|43.8912|0.04660 / 0.05320|

## 内存

单位GiB；均为每轮原scope（maximum）再取三轮中位数；当前 / 冻结上限。进程峰值可能发生在启动，private commit不是物理RSS，不能单凭差值断言泄漏。

|场景|工作集峰值|全进程历史峰值工作集|Private commit峰值|GPU local usage峰值|
|---|---:|---:|---:|---:|
|空Editor|3.856 / 6.925 PASS|4.513 / 6.888 PASS|5.668 / 5.076 FAIL|0.777 / 0.779 PASS|
|9 Cube|3.909 / 5.885 PASS|4.781 / 6.179 PASS|5.588 / 5.028 FAIL|0.784 / 0.789 PASS|
|65-pass Compute|0.846 / 3.159 PASS|1.798 / 4.199 PASS|1.008 / 0.974 FAIL|0.054 / 0.048 FAIL|
|Resize/Churn|1.005 / 3.340 PASS|1.959 / 4.271 PASS|1.010 / 0.947 FAIL|0.056 / 0.050 FAIL|

## 全部冻结失败项

以下为实测失败，包括计数差异；不因时序改善、PSO预热后稳定或D036而忽略。单位沿用字段名；bytes列已转GiB。

|场景|指标(scope)|当前|M0|上限|超上限|
|---|---|---:|---:|---:|---:|
|空Editor|descriptor_cpu_ms (p50)|0.128500|0.078400|0.088250|45.61%|
|空Editor|private_commit_bytes (maximum)|5.667984|4.700020|5.075695|11.67%|
|空Editor|touches (median)|120.000000|108.000000|108.000000|11.11%|
|空Editor|transition_barriers (median)|75.000000|74.000000|74.000000|1.35%|
|空Editor|queue_entries (median)|193.000000|190.000000|192.000000|0.52%|
|空Editor|queue_peak (median)|198.000000|190.000000|192.000000|3.12%|
|空Editor|pso_compiles_total (median)|256.000000|255.000000|255.000000|0.39%|
|空Editor|native_library_misses_total (median)|248.000000|247.000000|247.000000|0.40%|
|9 Cube|native_record_cpu_ms (p50)|4.101650|3.929350|4.064950|0.90%|
|9 Cube|descriptor_cpu_ms (p50)|0.135950|0.086350|0.090000|51.06%|
|9 Cube|private_commit_bytes (maximum)|5.587986|4.707287|5.027851|11.14%|
|9 Cube|touches (median)|143.000000|128.000000|128.000000|11.72%|
|9 Cube|transition_barriers (median)|87.000000|86.000000|86.000000|1.16%|
|9 Cube|pso_compiles_total (median)|258.000000|257.000000|257.000000|0.39%|
|9 Cube|native_library_misses_total (median)|250.000000|249.000000|249.000000|0.40%|
|65-pass Compute|private_commit_bytes (maximum)|1.007664|0.937031|0.974216|3.43%|
|65-pass Compute|gpu_usage_bytes (maximum)|0.053970|0.048420|0.048420|11.46%|
|65-pass Compute|queue_entries (median)|68.000000|57.000000|57.000000|19.30%|
|65-pass Compute|queue_peak (median)|68.000000|57.000000|57.000000|19.30%|
|65-pass Compute|pso_compiles_total (median)|143.000000|141.000000|142.000000|0.70%|
|65-pass Compute|native_library_misses_total (median)|141.000000|139.000000|140.000000|0.71%|
|Resize/Churn|private_commit_bytes (maximum)|1.009987|0.939369|0.946964|6.66%|
|Resize/Churn|gpu_usage_bytes (maximum)|0.055679|0.050129|0.050129|11.07%|
|Resize/Churn|pso_compiles_total (median)|143.000000|141.000000|141.000000|1.42%|
|Resize/Churn|native_library_misses_total (median)|141.000000|139.000000|139.000000|1.44%|

冻结指标及Profiler比较共138项：113 PASS / 25 FAIL。比较脚本exit=1，FAIL保留原JSON/CSV及所有原始失败文本。

## 统计关闭对照

ON是三轮p50中位数，OFF只有单轮p50。差值=ON/OFF−1，仅为观测；两种模式都开启Profiler与时间戳读回。OFF不可用的descriptor/state计数保持空值。

|场景|CPU ON|CPU OFF|差值|GPU队列 ON|GPU队列 OFF|
|---|---:|---:|---:|---:|---:|
|空Editor|14.5457|14.2447|+2.11%|14.7094|14.4404|
|9 Cube|15.9056|15.9773|-0.45%|16.0932|16.1375|
|65-pass Compute|18.5344|18.4616|+0.39%|18.6612|18.5858|
|Resize/Churn|20.3571|20.3048|+0.26%|20.4744|20.4404|

## 合法性、图像与恢复

16轮程序exit0、无超时；每轮120个有效样本，Fence completed>=submitted，记录的原生验证错误为0。全部原生黄金图payload SHA与对应M0完全相同；Compute/Resize另通过全像素CPU oracle。8轮Editor有前台确认截图。PSO是否预热后稳定与其累计总数是否超阈值分别判断。
独立审核109项，状态PASS；包括1516源码输入中1514项不变及2项声明的测试修复、6个原配置/布局/材质、16轮二进制/样本/黄金图/模式/恢复。没有改动生产代码；用户原dirty保留。

保留3次拒收：9 Cube第二轮两次均exit0/黄金图匹配/恢复通过，但Windows安全中心PickerHost占据前台，未满足前台/截图条件；failed-attempts/perf-3d-02-foreground-01和02保留原始数据与三项分析失败。用户确认处理对话框后用原激活脚本重试。Compute首次尝试在采样前报Another debug message capture is active，旧EXE及失败完整保留；Test两文件将外层捕获Finish/reset后交由逐帧probe，并增加结束WaitForGpu/ErrorCount断言。全进程complete_message_evidence明确false；独立零错误结论仅限逐帧probe范围，初始化、Shader准备及退出不具有完整的全进程消息证据。所有重试均按预先存在的有效性规则，不按性能快慢选择。

## 限制及后续

- 本次120帧窗口不是长时间泄漏压力测试。RSS/private超限要后续拆分启动、资源缓存与allocator占用，不等于已证实无界泄漏。
- 空Editor首轮退出allocator警告32条/12240bytes，M0原空场景也为32条/12240bytes，来源同为Type/Material；保留历史问题。各轮计数在independent-audit.json。
- 性能优化应优先按本表实测FAIL调查descriptor、private commit和状态/PSO计数；不削弱recording owner、Fence或资源生命周期协议。
- 冷启动/PSO等待仅保留日志及运行总时长，本轮未建立新的受控冷启动阈值。不会将当前CPU/GPU elapsed改善归因于某一单独改动。

## 证据与复现

产物根：`F:\AiluEngine\TestArtifacts\RHI_Rebuild\Performance\2026-11-03\final-m15-01`。

- `preflight.json`、`source-boundary.json`、`staged-runner-provenance.json`、`suite-progress.json`、`independent-audit.json`。
- 每轮`command.txt`、`run-summary.json`、`workspace-integrity.json`、原始CSV、`performance-analysis.json`、黄金DDS及日志；Editor另含`profile.csv`/前台PNG。
- `m0-frozen-performance-summary.json`是原M0 JSON逐字节副本，比较输出为`performance-comparison.json/.csv`。
- `run-performance-suite.py`及`resume-fixed-performance-suite.py`记录全部实际命令；suite-attempt-01/02/03及harness-fix-manifest保留拒收和版本边界；只允许fresh目录，重复实验需创建新任务目录，不能覆盖本轮。
- 分析：`python -B Test/AnalyzeRhiPerformance.py <run>`；比较：`python -B Test/CompareRhiPerformance.py <M0_JSON> <candidate_root>`。

---

## 历史：补测前的性能交接记录

# RHI rebuild performance handoff

2026-11-03 D114 update: the RTX5070 host restored the original M0/M14 raw evidence and passed final key correctness. FINAL-07 remains DEFERRED under D036; two single Editor samples are not a repeated frozen performance matrix. Prior FAIL/thresholds remain unchanged. The D107 text below describes the other host and is retained as historical context.

2026-11-03, M15 / D107. Performance is deferred under the user's global D036 decision and this run's key correctness scope. This report does not grant performance acceptance.

## Evidence and comparison limits

The original M0 thresholds and each milestone's measured failures remain in `progress.md` (T0.4, Validation, Known Follow-ups). They have not been relaxed. M1/M2/M3 descriptor CPU costs and process-memory differences, subsequent matrix failures and cold startup/PSO waits remain unresolved. Their prior machine, binary, workload and environment restrictions still apply.

This checkout is `C:/Users/liusongchen_e/OneDrive/AiluEngine`. M14's documentation describes another host (`C:/Users/BoomBac`, RTX5070). Its referenced raw artifacts are absent here. A result from the current machine cannot be compared with that host's timings as a controlled before/after sample. M15 does not fabricate or reconstruct missing M0/M14 values from prose.

## M15 scope

- Debug preset only, engine profiler ON; no Release or develop measurements.
- No complete four-workload, repeated median performance matrix was requested for this key correctness pass. FINAL-07 is deferred / not remeasured, not measured PASS.
- GPU readback/stress and capture workloads serialize or add overhead; their wall time is evidence of execution, not production GPU busy time or an optimization claim.
- State/descriptor retirement, bounded live ownership, correct Fence completion and absence of correctness regressions remain required regardless of performance deferral.
- Static object sizes and cache ownership are recorded in `evidence/M15/static-audit.md`. Size probes are not whole-process memory measurements.
- Some native/lifetime correctness processes overlap the long production matrix on independent devices/resources. Their timings are not isolated benchmark samples; no performance acceptance is inferred from them.

## Follow-up

Use a separately scoped optimization task with a same-host, same-driver, same-preset M0-compatible baseline. Retain the existing frozen thresholds and raw PASS/FAIL, measure CPU recording/submission and descriptor costs separately, record PSO/library counters, and distinguish RSS/private-commit differences from demonstrated resource leaks. Do not weaken the registry, descriptor recording-owner or Fence protocols to improve a timing result.
