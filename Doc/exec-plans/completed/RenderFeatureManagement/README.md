# Render Feature Management

## Purpose

让 Editor、自动化和各视图对 Feature 启用行为有一致的解释，并把实例与 GPU 输出的生命周期放回明确的 owner。

## Scope

实现视图启用策略、显式注册和 Fog/DDGI 资源发布三个阶段。

## Non-goals

重写 RenderGraph 排序、变更 shader ABI、迁移序列化设置、开放动态插件。

## Architecture Constraints

Renderer 负责视图管线，Feature 负责 Pass、资源和历史，RenderGraph 负责资源版本与同步。Engine 无 Editor 依赖。
RenderRequest 的 shader 掩码保留现有语义。现有 GPU 验收仍覆盖非 RenderGraph 路径。

## Baseline

Renderer 构造 12 个内置 Feature，调度 9 个。Editor 另借入两个 Feature。
BeginScene 重写持久开关，DDGI 与 Fog 在通用循环外接线。

## Target Outcome

运行时覆盖在相机与探针之间保持稳定。注册行为和所有权明确。本视图只发布实际可用的资源。

## Relevant Files

- Engine/Inc/Render/Features/RenderFeature.h
- Engine/Src/Render/Renderer.cpp
- Engine/Src/Render/Features/{RayTraceGI,VolumetricFog,DDGI}.cpp
- Editor/Src/{Widgets/EditorLayer,Automation/AutomationCaptureService}.cpp
- Doc/architecture/rendering.md

## Milestones

| 阶段 | 独立验收 |
| --- | --- |
| M1 视图策略 | 模式默认值与显式覆盖矩阵、实际 Pass 列表、探针不改变 denoiser 激活、Debug 构建 |
| M2 注册与生命周期 | 注册顺序、Editor 解绑、默认 Raster 无 RayTraceGI 重量级初始化、切换、Debug 构建 |
| M3 资源发布 | Fog/DDGI 有效输出及显式依赖、命名 Pass 捕获、现有后端验收、Debug 构建 |

每阶段通过验收、更新进度并审阅 diff 后再进入下一阶段。

## Known Follow-ups

未调度实验 Feature 的产品状态与最终移除由其使用方决定。

## Resume Protocol

阅读 README、progress 和当前阶段文件，再核对架构文档和现有 dirty diff。
