# Progress

## Current Milestone
COMPLETE（2026-11-30）。M1/M2 均已验收；本机完整 A/B 及报告完成，已归档。详细分布与适用限制见 results.md。

## Progress
- 本机恢复：交接包来自 I:/Downloads/OneDrive_1_2026-11-30/AiluEngine_RenderScratch_Handoff_20261130；全部证据目录已恢复到 F:/AiluEngine/TestArtifacts/。
- 新证据根目录 F:/AiluEngine/TestArtifacts/RenderScratchSlices_Local_20261130/；新建 optimized/build 和 debug/build，使用 D:/VS2026 与 Python 3.14.7。
- HEAD 匹配交接的 17ace692e590b3c982005f475f66cbe7621e4f8e；ScenePreparation 两文件匹配 source-a，Graph 有独立资源生命周期功能改动。
  保留该改动并冻结本机 source-a；B 只合入候选 Scratch 差异，不能整文件覆盖 Graph。原机器数据不与本机数据混用。
- 本机 A/B 三组各三次（18 次 Release）全部 PASS；Graph Compile P50 chain -27.12%、fanin8 -25.95%，P95 也满足改善判据。
  chain P99、prepare.1k 整帧/前端均 NO_CLEAR_CHANGE；未宣称整帧加速。已更新 memory-allocation.md，比较器回归 17 项通过。

### 交接前历史（原机器，以下不是本机最终状态）
- 已确认当前三个 Graph map 和 Scene 局部容器，以及 SceneRenderPreparation 的 owner 与 JobSystem 完成语义。
- 用户确认本轮同时做 Release 切片 A/B。
- 独立优化基线配置在 F:/AiluEngine/TestArtifacts/RenderScratchSlices_20261130/optimized/；重型 profiler/Tracy/debug-layer/PIX 全部 OFF，/O2 + PDB。
- 初次配置 FreeType 下载失败，改用 F:/AiluEngine/build/debug/_deps/ailu_freetype-src 的现有 2.13.3 缓存后配置通过，保留首次失败日志。
- 三份选定生产源码已保存到 source-a/，B 候选在 source-b/；A 优化构建已完成（build-a.log），尚未应用迁移。
- 新增内部任务 join guard 与针对性测试并已构建运行，尚未接入生产 B 实现；覆盖 Worker 异常、调用方中止和捕获释放先于回收。
- 基础生命周期/Graph smoke 已通过：52177 检查、0 失败；日志 lifetime-baseline/smoke.log。
- B 候选三份源码已准备在 source-b/，尚未应用到 checkout，A 源码逐字节匹配 source-a/。
- E2E runner 配置目录修正后 44 项单测通过；独立 Debug prepare.1k 参考 300 样本正常退出并 PASS，路径见下。
- 正式 A 两次尝试均在 cpu.graph.chain 的 CPU idle preflight 被拦截，native 未启动，没有有效 Release 性能数据；fanin8 / Scene 正式采样未开始。
  两次目录为 a-runs/20261130-182607-d7f99d80 与 a-runs/20261130-182916-5bedae88；均保留 BLOCKED 结果。
- 用户要求暂停，已停止继续迁移、编译和采样；进程清单确认没有本任务 Editor / Benchmark / Python / cl / link 进程，仅有空闲 MSBuild reuse nodes。
  A 二进制保存在 source-a/binaries/，源码/harness hash 保存在 source-a/hashes.json。

## Decision Log
- 2026-11-30 本机用户选择“等另一任务空闲后采样”：GPU Memory Allocator 正在并行构建及运行 RhiValidation，保留其进程，不重叠正式性能采样。
- Graph map 的嵌套 value 必须同为 PMR，保持算法与插入次序。
- Chunk 使用 preparation-owned arena 保留页，调用线程预留所有输出容量；独立向量供 Worker 写入，join 和合并后统一 Rewind。
- 使用现有 production Graph CPU fixture 和实际 render.cpu.prepare 场景 fixture；避免另写一份算法当性能证据。

## Surprises & Discoveries
- 本机标准比较器将 collection.render_cpu_runtime.source（每次不同的证据文件绝对路径）误作控制变量，导致有效 Scene 三次重复无法冻结。
  Identity 仅排除这个 provenance 字段，保留全部实际 runtime 设置；原始 run.json 不变。17 项比较器测试通过，新增回归确认 worker/window 差异仍被拒绝。
- Debug 场景生成器 body 已生成 fixture、GPU drain、Finalize，result.json 为 PASS/errors=0，但进程在 300s 期限未退出，保留为超时失败，不能计为正常退出证据。
- 首次实际 Editor Debug 参考没有样本，原因为 E2eBenchmark.Stage 未传 --editor-user-dir，staged runtime 配置未被读取，触发 Native validation debug-layer 校验。
  测试 runner 补上显式 staged runtime 用户目录；不修改引擎验证门槛，A/B 都使用修正后相同 runner。
- JobGroup 完成不等于 callable 捕获释放，且原 Chunk 路径没有消费失败 future。迁移要保留 WaitHandle 并 join 全部任务后检查结果。
- Scene preparation 内部 header 仅由相关实现使用，增加专用 arena 不需要扩大 public Renderer 接口。

## Validation
- 本机 B Debug prepare.1k：debug-reference-b/20261130-212902-e2e-3da53eea/render.cpu.debug.prepare.1k/01/summary.json，正常退出 PASS；M1 验收通过。
- 本机 B Debug：build-debug-b-retry.log 通过，确认重编 RenderGraph.cpp / Renderer.cpp / SceneRenderPreparation.cpp；lifetime-b/smoke.log 为 52177 checks / 0 failures。
  build-debug-b.log 首次因 Copy-Item 保留候选旧时间戳而未重编，未作为 B 验收证据；随后显式更新时间戳并重新构建。
- 本机 A fanin8：a-runs/20261130-212424-ccaf3ecc/cpu.graph.fanin8.1000.on，3 repeats 全部 PASS。
- 本机 A prepare.1k：a-runs/20261130-212501-e2e-4c3603c3/render.cpu.prepare.1k，3 repeats 全部正常退出 PASS。
- 本机交接包校验：package-verification.json，5491 个文件大小/SHA256 全部匹配。
- 本机 Release A：build-a.log，Editor 与 CpuWorkloadBenchmark 构建通过；source-a/binaries.json 保存二进制哈希。
- 本机运行器：runner-tests.log（44 项 E2E）和 cpu-runner-tests.log（10 项 CPU）通过。
- 本机 Debug：新目录配置通过；首次命令的附加目录参数被 CMake 忽略，已停止误用默认目录的本任务构建。
  改用证据目录 cmake/CMakePresets.json 的 build-debug 桥接，不修改仓库 preset；降低编译并发后继续，最终日志 build-debug-a-isolated-retry.log。
- 本机 A/B 尚未采样；另一任务正在独立 worktree 构建/验证，用户选择等待其空闲。
- 本机 Debug 隔离构建最终通过：Editor、Player、RenderScratchSlicesSmoke；lifetime-a/smoke.log 为 52177 checks / 0 failures。
- 本机 Debug prepare.1k：debug-reference-a/20261130-212227-e2e-26b9c7be/render.cpu.debug.prepare.1k/01/summary.json，正常退出 PASS。
- 本机 A chain：a-runs/20261130-212349-35645154/cpu.graph.chain.1000.on，120 warmup / 300 samples / 3 repeats 全部 PASS。
- 基础 lifetime/Graph CPU smoke：lifetime-baseline/smoke.log，52177 checks/0 failures。
- runner 单测：e2e-runner-tests-retry.log，44 tests PASS。
- Debug 实际参考：debug-reference-a-retry/20261130-181943-e2e-4e50ba33/render.cpu.debug.prepare.1k/01/summary.json，PASS。
- A 正式采样两次 BLOCKED，不构成效率证据。B 尚未应用、编译或测量。

## Blockers
无当前 blocker。原机器 CPU idle preflight 两次失败保留；本机按用户选择等待另一任务空闲后已完成全部采样。

## Next Step
本任务已完成。不扩展全引擎迁移；后续代表性场景/chain 尾部诊断见 results.md。

## Outcomes
M1/M2 已完成；B 保留在工作区。结果见 results.md；源码、二进制、原始重复、失败记录均保留，无自动提交或推送。
