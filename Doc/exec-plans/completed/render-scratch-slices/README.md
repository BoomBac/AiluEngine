# RenderGraph / SceneRenderPreparation Scratch slices

## Purpose
将用户指定的局部容器迁移到合适的 Scratch 生命周期，并对这些切片做 Release A/B 效率诊断。

## Scope
RenderGraph::Compile 的 dependency / unique-dependency / in-degree 三张表；SceneRenderPreparation 的 gi_data_indices、prepared_materials、
PrimitiveBuildChunk 及其输出数组。包括嵌套 PMR、任务 join/异常路径、Debug 正确性、固定切片 Release A/B。

## Non-goals
不迁移全引擎容器，不改持久缓存默认分配器，不把成员 Vector 改为 FrameVector，不改依赖算法/实体遍历/primitive 合并顺序，不运行全量性能矩阵。

## Architecture Constraints
源码是实现依据。PMR 容器先析构再 Rewind；跨任务输出由 SceneRenderPreparation 所有的专用任务 arena 持有，不能借用 Worker TLS 的局部 scope。
调用线程预分配 Chunk/输出容量；Worker 只填充自己的预留区间，不并发访问非线程安全 arena。所有已提交任务（包括异常路径）完成后再合并/回收。
成员 _scene_primitives/_primitive_data 的容量复用，以及 _gi_cache/_material_data_cache 持久生命周期保持原状。

## Baseline
已有 Heap/Linear/Frame PMR 适配层已通过 Debug；本任务开始时指定局部容器仍使用 STL 默认分配器。
RenderGraph 有 production Compile CPU fixture；Scene Preparation 有 render.cpu.prepare 实际 Editor fixture。
工作区已有其他未提交改动，保留它们；A/B 只改本任务实现。先固定 A，再修改源码。

## Target Outcome
正确的嵌套资源传播和任务输出 lifetime；Debug 构建与针对性回归通过；三次独立 Release 重复的 A/B 数据有负载 oracle、构建/源码身份及范围说明。

## Relevant Files
Engine/Src/Render/RenderGraph/RenderGraph.cpp；Engine/Src/Render/SceneRenderPreparation.{h,cpp}；
Test/CpuWorkloadBenchmark.cpp、RenderCpuBenchmarkDriver.h、E2eBenchmarkCases.json、RunBenchmark.py、RhiValidation；
Doc/architecture/{memory-allocation,rendering,threading,render-graph}.md。

## Milestones
- M1：保存 A 基线、实现容器迁移与任务内存生命周期、针对性测试和 Debug 构建验收。
- M2：同一 fixture 与配置的 Release A/B 切片诊断、证据报告和归档；只有 M1 通过后构建/测量 B。

## Global rules
仅运行所选切片；原机器产物在 F:/AiluEngine/TestArtifacts/RenderScratchSlices_20261130/，本机续跑在
F:/AiluEngine/TestArtifacts/RenderScratchSlices_Local_20261130/。两机数据不混用；比较前停止所有编译。
Graph compile cost、实际 Scene Preparation 工作负载下的前端/整帧 CPU 成本分开；不将微基准或 GPU queue elapsed 当整帧/GPU busy。

## Known Follow-ups
实际收益由 A/B 决定；如果噪声/范围不支持稳定加速结论，明确报告。图像/负载 oracle 与完整视觉验收分开。

## Current Milestone / Outcomes
M1/M2 已于 2026-11-30 完成。Graph Compile P50/P95 改善，实际 prepare.1k 未检出整帧/前端明确变化；详见 [results.md](results.md)。
进度、决策、异常与验证记录见 [progress.md](progress.md)。无自动提交或推送。

## Resume Protocol
读取 README.md、progress.md 和当前 milestone；检查 diff 与证据目录，不重读历史任务或重复基线。无额外授权不迁移其他业务容器。
