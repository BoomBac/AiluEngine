# M4 — Batch Tuning & Architecture Convergence

> 前置：M3 PASSED。目标是收敛、证明收益，不继续扩张调度架构。

## Purpose / Scope

评估流式调度相对于整帧调度的真实收益、CPU 前后端竞争与 GPU 饥饿变化，调优少数参数并清理重复路径。完成后默认路径简单、有界、可维护；如有场景回退，先归因修复，不靠隐藏降级画质或同步掩盖问题。

## Baseline / Relevant Files

README Preflight 证据、M1/M3 traces、progress；通用 GpuCommandWorker、GraphicsContext、Application、RenderingStates、FrameResource、CommandBufferPool、D3DQueue、现有 Performance Benchmark 及 Tracy/PIX 采样设施。以实际 M3 代码为准。

## T4.1 — 可重复的性能矩阵

冻结相同 commit 的临时 A/B admission toggle（整帧开始 vs 流式 Begin，使用同一 scheduler）；同时与 Preflight 的原始基线比较，区分 M1 scheduler 改动与 M3 流式改动。优先使用现有 fixture/场景，不建立新的 benchmark framework。若本次修改改变 instrumentation，旧/新同时使用等价采样，不能将 Debug/GBV 与低开销性能结果混比。

| 场景 | 设置/目的 | 重点观察 |
|---|---|---|
| Small | 空或极少 draw 的 scene、简单 UI | 调度固定开销、额外 list/submit、P95 抖动 |
| CPU-bound | 固定较低 GPU workload、较重 CPU render frontend/recording | 同帧重叠、关键路径、首 submit、WaitForRender、worker/main 竞争 |
| GPU-bound | 主要加重 shader/像素 workload；PIX/时间戳确认 GPU 负载 | GPU busy/idle、FrameSlot/Swapchain wait、提交过早是否只增加 overhead |
| High DrawCall | 大量独立 draw、固定相机与可比较材质/场景 | batching、长尾、Job balance、CPU 与 GPU memory peak |

如已有同一场景满足多个类别仍分别记录对应设置与证据；不要用帧率低简单定义 GPU-bound。优先禁用 VSync 观察吞吐，另用实际正常 VSync 配置验证帧节流/稳定性；A/B 必须使用相同分辨率、输出、相机/seed、质量、PSO/Shader warm cache、GPU/驱动、后台状态、Job count、捕获/验证开关。记录温度或背景负载异常，不能选择性删除坏结果。

每配置建议至少 120 帧预热（或以 PSO/缓存稳定为准），采样 600 帧或约 20–30 秒（取足以稳定统计者）；至少 3 次 A/B 配对复测，交错次序减少 warm cache/温度偏差。若运行成本较高，先 1 次筛选候选，只对 baseline、最终候选与疑似回退场景完整复测。保留每次原始输出，不复制大量日志。不要反复全量 build 调常量；必要时用非 shipping 临时 config，在帧边界生效。

## T4.2 — 关键指标及判定方法

| 指标 | 采集及解释 |
|---|---|
| Frame time P50/P95/P99、吞吐 | 同一测量窗口、CPU 帧界与 GPU 帧界分开；用帧时间优先，不对瞬时 FPS 直接平均 |
| Frontend / Backend CPU 时间 | 记录有效 CPU 工作、wall time、各 job sum/max；不把 job sum 当关键路径 |
| 同帧 overlap | 有效 frontend 区间与任一 native recording/submit 区间交集的 union；exclude wait；明确 frame ID |
| First enqueue→first record/submit | 记录真实首批次执行，不含仅入队或未提交列表；分别比较 M1、M3 |
| WaitForRender / WaitForWork / Join / Backpressure | 可分解出帮忙执行 Job 的时间、阻塞/等待；不把 Wait zone 全算作 CPU spin |
| CommandGroup / Native list / Queue Submit / Fence Signal | 每帧数量与峰值；额外 barrier list 同样计入 |
| GPU frame time / idle gap / Present / FrameSlot wait | PIX/时间戳、queue 轨道；Present 耗时不等于 GPU 执行耗时 |
| Memory | CommandPool live/peak、录制批次/ingress 峰值、RHI allocator/list pool、descriptor/RT/Upload pool、CPU/GPU memory |
| Stability | 错误、丢帧/跳过 draw、断言、shutdown、capture output 与数值一致性 |

性能门禁建议值（计划作者选定的初始标准，执行者需在 baseline 阶段记录实际噪声并冻结，不得见到结果后放宽）：

- 小场景、GPU-bound、高 DrawCall、CPU-bound 均无明确回退：同配置配对 P50 退化不超过 `max(5%, 基线重复测量噪声上限)`，P95 不超过 `max(10%, 基线噪声上限)`；显著的 P99 长尾必须解释并修复。噪声过大无法判定时，增加样本或控制环境，不能以噪声为借口自动 PASS。
- CPU-bound 代表场景须出现可复现的同帧重叠与首提交延迟下降，且真实 frame time / critical path 至少有超过重复噪声的改善之一；若无 throughput 改善，报告 GPU 节流/CPU 资源竞争的证据，不能宣称性能提升。若代表性 CPU-bound 无可证收益，M4 BLOCKED，保留安全旧 admission 路径等待用户决定，不默认启用 streaming。
- 任何配置均不得改变 GPU 输出/渲染质量、漏 draw、资产可见性或正确性。CPU/GPU memory 与 list/descriptor 数不无限增长，提交频率增加须对应实际收益；若峰值显著回退，明确预算、归因并修复或经用户认可再接受。

注意：截图中 Main/Render 等待明显只是优化动机，不是实际可节省的毫秒数。不要把理论流水线吞吐模型作为验收依据。

## T4.3 — 调少数参数，避免过度设计

按顺序进行，只有 trace 显示问题才修改：

| 参数 / 改动 | 初值 / 比较候选 | 权衡 |
|---|---|---|
| target batch cost | 1024，粗测 512 / 2048 | 太小 list/submit 开销，太大首录制与首提交延迟 |
| max groups / batch | 8，必要时 4 / 16 | small pass 合并、重组不拆 |
| max outstanding batches | 6，必要时 3 / 4 / 8（不超过合适的 Job 资源） | parallelism vs Main/Worker 竞争、内存与 head-of-line |
| submit coalescing | 立即连续 prefix / 有限聚合窗口或 ready-list 阈值 | 低延迟与 QueueResourceState/Signal 成本；不无限等待 |
| ingress watermark | 依据 M3 实测正常峰值与允许预算设置高低水位 | memory vs producer stall；保留 terminal/stop liveness |

不做笛卡尔积扫参；先用 Tracy 找具体瓶颈，一次只改变一项，记录结论，选一组合理默认值。不要因测得某单场景极佳而增加动态控制器、每 pass 参数数据库或复杂 work stealing 策略。若现有 EstimateRecordCost 对 heavy draw 明显不准，只修正能从统计证明的问题。禁止为了更高 overlap 盲目提高 CPU 优先级或增加 worker 数。

Submit / ready prefix 本来就有 CPU 串行资源状态解析成本：统计 QueueResourceState CPU 时间、额外 barrier list 与提交次数。若 coalescing 改变了边界，必须再跑 M1 顺序及 M2 版本/interop 用例。任何情况下 terminal 与 Upload/外部同步仍按约定的实际顺序。

## T4.4 — 架构收敛

- 复查 `GpuCommandWorker.h/.cpp`、GraphicsContext 的唯一 owner；不允许 D3DContext 残留旧 scheduler、通用层反向 include DX12、重复 CommandGroup/SubmitParams、RunAsync/RunSync 的复制算法。
- 将必须的配置收敛为少量内部常量/已有开关。若性能门禁通过，默认启用 streaming，删除仅用于过渡的 legacy frame-gate A/B 路径或实验开关；保留单线程运行、graphics jobs off、必要 capture/debug 安全策略（仍同一核心）。如果 capture fallback 仍存在，优先收敛为 owned metadata；若必须保留，明确限于该场景且具有回归证据，不伪装功能已完全迁移。
- 删除已无使用的 `_cmd_wait_cv`、frame handshakes、旧统计字段/辅助函数时，全仓查引用（含 Test、generated/reflection、脚本、文档）。只清理本任务产生或替代的逻辑，不做无关代码清扫；按正常生成流程更新反射文件，不手改。
- 更新 `Doc/architecture/threading.md` 与 `rhi-dx12.md` 等相关长期文档：明确 owner、frame begin/seal/complete、registry add-only publication、sequence flush、GPU completion 区别、stop/restart 与 native hook；当前架构事实与 ExecPlan 结果区分。文档中不要保留已被替代的 RunAsync 旧路径描述。

## T4.5 — 最终验收与交付

| ID | 验收 | 判定 |
|---|---|---|
| M4-01 | 四场景完整 A/B 与原始 baseline 对照 | 通过 T4.2 性能门禁；数据、配置、Tracy/PIX 证据可回溯 |
| M4-02 | 多分钟稳定运行、反复 scene/模式切换、资源 churn | 队列/批次/list/memory 水位稳定；无泄漏或错误 |
| M4-03 | 默认路径功能回归 | M1/M2/M3 核心 oracle（CMD-WORKER、STATE-OVERLAY、DESC-WORKER、BUFFER-DYNAMIC、FRAME-POOL、CMD-RESIZE-STOP、实际 offscreen/UI/capture 等）按影响范围复跑；真实 GPU 关键路径零新增 Debug/GBV error |
| M4-04 | 架构和最终构建 | 唯一通用 owner、backend-neutral scheduler、无重复逻辑；build-debug 通过；相关 architecture docs 已更新 |

最终在 progress.md Outcomes 写一张摘要表：每场景 baseline / M1 / final P50、P95、first submit latency、有效 overlap、WaitForRender、list/submit 数与内存峰值；附原始 evidence path，标注测试环境/未测项目。记录最终默认参数、代码路径、删除项、仍存限制和已知风险。若某项未测写 NOT RUN，不用编译或人工观察替代真实 GPU oracle。

### Acceptance Criteria — 验收 Checklist

- [ ] M4-01～04 全通过，四场景均无不可接受回退，CPU-bound 有可复现收益。
- [ ] M1 的上移结果保持；M2 发布、M3 frame protocol 不被优化参数破坏。
- [ ] 性能/内存/队列背压证据充分；GPU 证据与 CPU 证据分开。
- [ ] 单线程、Graphics Jobs off、Editor/Player/offscreen/窗口路径正常；失败/停止处理正确。
- [ ] 已删除不需要的旧实现和过渡配置，或记录仍保留的明确理由/用户授权。
- [ ] progress.md Outcomes 与长期架构文档更新；仅在当前计划全部通过后提出是否继续缩小 WaitForRender / Present 同步范围，不自行实现。
