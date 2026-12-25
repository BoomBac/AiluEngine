# M4 — Optimization & Backend Portability

> 状态：Pending。前置：[M3](m3-rendering-modules.md) Gate 通过（或有明确 Profiling 数据驱动）。

## Objective

以 Nsight/PIX/RDG 实测输出为依据做 GPU 模拟与绘制优化，并在 Vulkan 后端恢复可用后验证同 ABI 可移植性。

## Candidate Optimizations (Evidence-Driven Only)

- **Threadgroup A/B**：`64` / `128` / `256` 对比，不假定 warp=32。
- **GPU cull / compaction / indirect dispatch**：按需替代固定 `ceil(N/128)` groups 的空跑开销；组内 prefix sum / warp 优化保留普通 atomics 参考版本。
- **Pool 合批与 LRU budget**：减少多小 emitter 碎片与 draw call。
- **AoS vs hot/cold SoA**：仅在 profiling 证实 AoS 带宽为瓶颈时拆分。
- **Async compute queue**：仅在 Nsight 确认可重叠后引入；明确 compute signal、graphics wait、下一帧写等待上帧 draw read（ping/pong state 或 frame ring）、queue ownership 与 stage/access。
- **Weighted Blended OIT 候选**：避免大量细小重叠粒子排序并降低闪烁，但颜色/遮挡为近似且增加 RT/blend 带宽；单独评估 HDR/曝光/TAA/雾与透明层兼容性，不作首版前提。

## Backend Portability (Vulkan)

当前 Vulkan 后端另任务暂停，M0 仅做静态 ABI/编译路径确认；正式验收须待 VK 真实可用后执行：

- 映射 Storage/Indirect usage、memory layout 及 shader stage/access（Compute shader write → DrawIndirect indirect read，Compute → Vertex shader storage read）。
- `VkDrawIndexedIndirectCommand` 20B，`firstInstance=0`（避免未启用 `drawIndirectFirstInstance` 要求）。
- 不强制 `multiDrawIndirect`、不依赖 DX12 command signature 特殊 root 参数或 API 特有 append counter。
- 开启 VK synchronization validation 验收完整屏障语义。

## Gate

- 所有优化项附 Nsight/RDG 前后对比与 `Doc/performance/<year>/YYYY-MM-DD-<topic>.md` 性能工程笔记；若 PS overdraw 主导则优先降低像素成本。
- 旧 CPU 路径行为与画面不变。
- DX12 与（可用时的）Vulkan 各自通过 validation layer。
