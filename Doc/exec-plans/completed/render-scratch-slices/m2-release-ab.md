# M2: Release slice A/B

## Workloads
Graph chain / fanin8 的 production Compile fixture，使用已声明规模（优先 1000 passes）。
实际 Editor render.cpu.prepare fixture（优先 1K primitives、0% visible），同场景 Debug reference、120 warmup / 300 samples / 3 independent repeats。
Graph 测 Compile 单独时钟；Scene case 使用现有明确标注的 CPU 前端/整帧范围，不假装它是函数内部独占时间。

## Procedure
停止所有编译后采集 A；M1 通过后仅重建必要优化目标，保持配置/fixture/相机/窗口模式/线程模式，停止编译后采集 B。
保留所有重复、失败、负载计数、像素 oracle、二进制 hash 和 source/build identity。按 runner idle/noise 规则分析，不选择有利单次结果。
若差异不稳定，再按 A/B/A 或报告无稳定结论，不宣称未经证实的帧率收益。

## Acceptance Criteria
A/B 都有有效且匹配的负载 oracle；报告每轮 P50/P95/P99、分配/保留页的适用证据、噪声边界与实际可归因范围。
不扩展全量性能矩阵。更新 architecture/进度/结果并归档。

## Acceptance
2026-11-30 本机验收通过：18 次 Release 运行全部 PASS，三组冻结 A 与 B 通过原始分布/控制变量校验。
Graph Compile P50/P95 满足现有改善判据；chain P99 与 Scene CPU 指标保留 NO_CLEAR_CHANGE。完整逐轮 P50/P95/P99、噪声和限制见 results.md。
