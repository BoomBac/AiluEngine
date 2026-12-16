# M2 — Final Release Benchmark & Comparison

> 前置：M1 PASSED。此时 ECS 生产实现已经完成；复用 M1 的 Debug 产物。本阶段不追加其他优化，不为获得好看的数字调整配置或删慢帧。

## Purpose / Scope

完成唯一的最终性能 cohort（B），与 M0 的 A 组做严格同口径比较。判断 ECS 数据访问重构是否降低单位访问成本和大场景 CPU 时间，同时确认没有牺牲正确性、稳定性或不合理地增加内存。

## Baseline / Relevant Files

`m0-baseline.md` 的锁定 8 case 列表、A-manifest、历史/新采集 A 的正式报告。`Test/BenchmarkUsage.md`、`Test/CompareBenchmark.py`、`Test/RunBenchmark.py`、`Test/RenderCpuBenchmarkReport.py`，及 M1 Debug 构建/测试日志。M0 的实际锁定配置优先于文档中的历史参考值。

## Step 1 — 完成最终正确性 reference

1. 核对 M1 实际构建对应当前最终源码、fixture/Shader hashes、工具版本。如果匹配的 Debug reference 已存在，复用。否则使用 M1 已编译的 Debug Editor/RhiValidation，为锁定的 5 个 renderer case 生成/复用各自确定性 fixture（同 A 的工作量与数据），并按 `render.cpu.debug.*` case 运行一次必要正确性采样；满足 runner 的 reference 规则，窗口模式与 Release 一致（通常 `--background`）。
2. 核对真正的 Scene Primitive、View、Visible Primitive、Scene Draw、Dispatch、Sort Item、Bucket、Batch、Graph 执行和图像验收范围。不要仅凭最终 Debug golden 自我验证：A/B 的实际工作量仍须保持一致。如果新版产出变了，先定位是否 ECS 回归，不能以更新 golden 掩盖缺失实体/漏画。
3. CPU Transform 微基准复用自身生产算法与数值 oracle；不需要再运行独立的全套 Debug CPU benchmark。M1 T2 已覆盖平移、旋转、缩放与插值等关键语义。

命令模板（以本地 `BenchmarkUsage.md`、runner help 和 M0 已锁定配置为准；fixture 已存在且 hash 一致则跳过生成）：

```powershell
pwsh -NoProfile -File Test/RunRhiValidation.ps1 -Case CREATE-SCENES -RenderCpuCase render.cpu.prepare.16k `
  -Executable '<matching-debug>/out/test/bin/x64/debug/RhiValidation.exe' -OutputDirectory '<task>/fixtures/render.cpu.prepare.16k'
python -B Test/RunBenchmark.py --case render.cpu.debug.prepare.16k `
  --executable '<matching-debug>/out/editor/bin/x64/debug/Editor.exe' --build-directory '<matching-debug>' `
  --fixture-root '<task>/fixtures/render.cpu.prepare.16k' --output-root '<task>/B-debug' `
  --warmup-frames 120 --sample-frames 300 --repeats 1 --background
```

该 Debug 运行是 correctness reference，不是第三套性能数据。无需重编译 Debug。如果 M1 之后因新发现而修复生产代码，必须重新通过受影响的 M1 gate 和对应 Debug references，且不得将修改前后的 B 结果混合。

## Step 2 — 唯一最终 Release 构建

使用匹配的隔离 `benchmark` / `build-benchmark` preset。尽量复用 M0 已建立且可增量重编译的隔离构建目录，不必为 B 建立另一份全量构建；A 的原始结果、exe/Engine hash、构建身份、必要原始证据已经保存在任务 A 目录或被不可变引用，不允许覆盖。若配置、源/目标身份不匹配，再单独配置合适的隔离目录。不要使用日常 `develop`、profiling-release 或带 Tracy 的构建作为正式结果。

```powershell
$env:AILU_BENCHMARK_ROOT = '<compatible isolated benchmark root>'
# 仅在必要时执行 configure：cmake --preset benchmark
cmake --build --preset build-benchmark --target CpuWorkloadBenchmark EditorTestHarness
```

正常路径只需一次 Release 构建调用（实际依赖由 CMake 决定）。记录编译配置、目标产物 hash、命令及 exit code。不得把 build 成功等同于功能正确。

## Step 3 — B 组采样

严格沿用 A 的 8 个 case、规模、统计开关、线程/窗口配置、fixture、Shader、seed、warmup/sample/repeats 与验证契约：

| 类别 | 必跑用例 | 采样 |
|---|---|---|
| Transform | `cpu.transform.flat` 10K / 100K；`cpu.transform.hierarchy` 100K | 120 warmup + 120 samples × 3 独立进程；Statistics ON |
| Renderer CPU | `render.cpu.prepare.4k` / `.16k` / `.64k`；`render.cpu.prepare_dirty.10`；`render.cpu.culling.16k.50` | 120 warmup + 300 samples × 3 独立进程；A 的 window/worker mode |

实际运行脚本可循环已锁定 case，但 benchmark 串行执行，等待每个进程正常退出。使用 M0 命令模板，把 `--output-root` 改为 `<task>/B`、`--golden-reference` 指向最终匹配 reference。保留全部原始数据、异常帧、runner 验证和重复进程报告。CPU idle/窗口 preflight 失败按原契约处理；不修改阈值、不降低工作量、不跳过 required oracle。

不运行 `cpu.suite`、`gpu.suite`、全部 E2E、全部 renderer case、额外诊断采样或本轮不关心的 GPU/JobSystem/DrawSubmission 微基准。可以在现有测试中顺手获取 `GetCpuPayloadUsage()` 或 memory counters（若已有低成本采集能力）；若不可用，用真实 page count/slot capacity 和 `sizeof` 记录估算，明确区分实测与估算，不做额外性能 cohort。

## Step 4 — A/B 对比

使用现有比较器：按照 `CompareBenchmark.py --help` 与归档 HOWTO 的 `freeze/import/compare` 流程，仅比较匹配 case 的数据。例如：

```powershell
# $a_runs 与 $b_runs 为同 case 的 3 个有效 repeat 目录/比较器要求的输入。
python -B Test/CompareBenchmark.py freeze --runs $a_runs --output '<task>/baselines/A-case.json'
python -B Test/CompareBenchmark.py compare '<task>/baselines/A-case.json' --runs $b_runs `
  --metric cpu_frame_wall_ms --output '<task>/comparison/case-frame.json'
```

A 已有可用 frozen baseline 时不要重复冻结；Transform 使用 `cpu_work_wall_ms`。按当前比较器支持的方式保存 B 的正式报告或冻结文件。若比较器拒绝不一致的 scope/配置/工作量，必须标为 INCOMPARABLE；不要更改比较器规则，只能补做受影响的合法样本或记录阻塞。不能为扩大优化收益只挑最快 repeat。

### 统一统计方法

- 每个独立进程计算 P50/P95/P99，最终展示各进程相应分位数的中位数，报告每轮 P50 和离散范围。不要把全部 3×样本合并的 P50 与“进程 P50 的中位数”混用。
- CPU 微基准：`cpu_work_wall_ms`、按实际完成实体数的等效单位成本、10K→100K 扩展关系。
- Renderer CPU：分别展示 `cpu_frame_wall_ms`、`cpu_main_work_ms`、`cpu_render_frontend_ms`、`frame_interval_ms`。若某子项不可用，标 `UNAVAILABLE` 而非 0。它们可能重叠，禁止加总；FPS 只允许由真实 frame interval 推算等效中位 FPS，不从 CPU wall 推算真实帧率。
- 同 case 的 P50 降幅 = `(A - B) / A * 100%`；加速比 = `A / B`（A、B 同 scope、同单位、非零）。同时检查 P95/P99、重复范围和 workload counters。
- 采用原比较器判据（文档中的 5%/10%/10% 参考阈值与跨重复范围条件，以本地实际实现为准）。明显超出重复噪声且口径一致才声称提升/回归。常规不增加 A/B/A 第三轮；边界噪声用 `INCONCLUSIVE` 说明。若比较器的正式发布规则要求额外复测，保留其未确认状态而不是宣称已冻结改进结论。
- 4K/16K/64K 的规模曲线必须使用同一指标；计算相邻规模边际成本 `ΔT/ΔN` 以及单位 Primitive 等效成本。不得用进程 CPU 采样比例或其他场景的假设值换算实际节省的帧时间。
- 保留可复核的实际 page table、已分配 Sparse Page 与 disabled/alive array 内存估算/实测口径；不能将 4 KiB/page 当成整个 ECS 内存成本，也不要将 CPU payload 与 allocator committed 重复相加。

### 报告最小结构

`comparison.md` + `comparison.json`（可复用现有比较器 JSON，不开发新 Dashboard）。

| Case | Metric | A P50 | B P50 | Δ% | A/B | A P95/P99 | B P95/P99 | 重复波动 | Validation / Conclusion |
|---|---|---:|---:|---:|---:|---|---|---|---|
| prepare.16k | cpu_frame_wall_ms | 待填 | 待填 | 待填 | 待填 | 待填 | 待填 | 待填 | 待填 |

只提供实际数据。报告回答：

1. 16K/64K 场景主线程和渲染前端分别改善多少？规模恶化是否缓解？
2. Transform 平面与层级性能是否改善？4K 小场景是否明显退化？P95/P99 是否恶化？
3. 本轮内存代价有多大？有何无法测量的项？
4. 现有工作仍包含全量 AABB/Primitive/Render Transform 更新；还有多少实际瓶颈，哪些不能归因于 ECS？下一阶段是否应直接推进 Persistent Render Scene？
5. 有无明显正确性、并发、构建或性能回归？本轮实际编译次数与未执行项是什么？

不将本次合并优化的总体改善拆成“每个子步骤独立提升百分比”，因为用户明确只要求 A/B 两组数据。没有中间数据就不能证明各个改动的独立贡献。不要声称超越其他商业引擎。

## Architecture Constraints

不得修改真实工作量来获得更好数据，不把正式串行 renderer 结果当成生产并行实测，不以诊断数据代替 Release。B 样本中若发现生产实现错误，回到 M1 修复，重新通过必要正确性并统一 B build identity；不继续扩展优化范围，不产生第三个正式优化阶段 cohort。

## Acceptance Criteria / Validation

- [ ] 选定 8 个用例均有有效 A、B、对应正确性、相同测量契约与原始证据；原始失败/不可用项保留，阻塞项不伪造通过。
- [ ] 报告包含统一 scope 的 P50/P95/P99、重复范围、实际 workload、规模曲线、内存代价、实际编译次数和限制；明确测量结果与优化推断的边界。
- [ ] 若存在可信的性能改善且无明确回归，记录可交付结论。若改善不显著，仍记录真实结果，标为 INCONCLUSIVE/NO_GAIN；若出现明确 regression、正确性问题或比较缺口，标 FAIL/BLOCKED 并说明，不将任务标成性能验收通过。
- [ ] 不以预设 50% 或 60 FPS 门槛替代实测结论，不因未达到猜测收益而继续实施无关优化。由用户决定是否保留无显著收益但有正确性价值的变更。
- [ ] `progress.md` 更新 Outcomes、Known Follow-ups、证据路径和最终状态。没有新的中间 benchmark cohort、没有覆盖旧基准或用户改动。

## Outcomes / Resume Protocol

本阶段结束后停止实施。若恢复时 B 的部分有效 case 已完成且 build/source identity 未变，只补未完成 case；若构建身份变化，不混合不同版本结果。最终输出简明 `comparison.md` 和可机读证据索引，保留 A/B 原始结果及必要测试日志，交由用户判断后续 Persistent Render Scene 计划。
