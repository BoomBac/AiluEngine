# Progress

## Current Milestone

已完成。M1、M2 均通过验收。

## Progress

- M1 场景准备提取已通过 Debug 构建和 DX12 回归。
- M2 已将 BeginScene 分成目标、设置、Pass 选择、绑定和录制步骤，构建和回归通过。

## Decision Log

Renderer 仍触发环境更新、场景准备和 ShadowSet；组件只持有场景准备数据并接收当前帧槽和视图参数。

## Surprises & Discoveries

普通视图裁剪和阴影视图裁剪都有蒙皮顶点缓冲刷新，提取后两个调用点均保留。
仓库无 Doc/exec-plans/TEMPLATE.md，使用 AGENTS.md 结构。
首次构建发现新组件直接使用 ECS::Entity，补齐 Entity.h 后重建通过。

## Validation

M1 通过任务文件 diff 检查及原生回归。13 个图快照、一个非 RenderGraph 输出帧和纹理调试回归均通过，D3D12 错误为 0。
证据与 Pass 顺序基线位于 `F:/AiluEngine/TestArtifacts/RendererSplit/ScenePreparation-20261120/native/stdout.log`。
M2 Debug 构建及原生回归通过。13 个视图的有序 Pass 名单与 M1 逐项一致。非 RenderGraph 输出和纹理调试回归通过，D3D12 错误为 0。
对照证据位于 `F:/AiluEngine/TestArtifacts/RendererSplit/ViewOrchestration-20261120/pass-order-comparison.txt`。

## Blockers

无已知阻塞。

## Next Step

本计划验收完成，归档。

## Outcomes

场景准备组件持有共享渲染数据。Renderer 按明确的视图步骤编排。
验收覆盖生产 RenderGraph 路径和一个非 RenderGraph 输出帧。硬件 DXR、像素对照及 Editor 手动交互未验收。
