# Renderer Preparation Split

## Purpose

将场景数据准备与视图编排的职责在源码中分开，减少 Renderer 直接维护的状态。

## Scope

提取场景数据 owner，随后整理每视图资源、Pass 选择和图录制的内部步骤。

## Non-goals

重写帧槽、裁剪或 RenderGraph 算法。变更 shader ABI、Feature 默认策略或 Editor 接口。

## Architecture Constraints

材质索引与 Primitive 数据由同一个 owner 维护。FrameResource 保持 GPU 缓冲所有权。裁剪、蒙皮和图录制保留同步顺序。
Renderer 负责编排视图，RenderPipeline 负责帧槽、相机枚举和窗口呈现。

## Baseline

纹理调试组件已提取。Renderer 仍直接持有场景表和灯光暂存，BeginScene 组合视图资源、Pass 和图录制。

## Target Outcome

场景准备对 FrameResource 和视图输入的依赖显式，Renderer 的视图路径按现有顺序分段。

## Relevant Files

- Engine/Src/Render/Renderer.cpp
- Engine/Src/Render/SceneRenderPreparation.cpp
- Engine/Inc/Render/Renderer.h
- Doc/architecture/rendering.md

## Milestones

| 阶段 | 独立验收 |
| --- | --- |
| M1 场景准备 | Debug 构建、Raster/Compute Path Tracing 多视图 DX12 回归 |
| M2 视图编排 | Debug 构建、实际 Pass 顺序与兼容路径回归 |

每阶段验证和审阅 diff 后进入下一阶段。

## Known Follow-ups

静态任务 Pass 队列的消费和销毁契约有独立的调用方迁移工作。

## Resume Protocol

阅读 README、progress 和当前阶段文件，再核对现有 dirty diff 与渲染架构。
