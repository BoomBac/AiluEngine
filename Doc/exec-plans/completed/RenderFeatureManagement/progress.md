# Progress

## Current Milestone

已完成。M1、M2、M3 均已通过各自的验收。

## Progress

- 已实现三态覆盖、每视图调度、Editor 与 Automation 入口。
- 新增现有 GPU 验收程序的 `--feature-policy` 模式。
- M1 已通过 Debug 构建、目标编译和 DX12 RenderGraph 回归。
- M2 已通过 Debug 构建、原生注册和视图回归、实际 Editor 回滚重开。
- M3 已迁移 Fog 和 DDGI 接线，Debug 构建和原生图依赖回归通过。

## Decision Log

覆盖为运行时三态。未覆盖时随当前管线默认值变化。RayTraceGI 关闭时回退到 Raster，保证 HDR 颜色生产者存在。

## Surprises & Discoveries

非 RenderGraph 路径仍用于 TAA 与 MotionVector GPU 验收。RayTraceGI 的原激活回调会更新 denoiser revision。
仓库当前缺少 Doc/exec-plans/TEMPLATE.md，计划采用 AGENTS.md 指定结构。
M3 的 standalone 测试使用真实 GizmoPass，需要补上 Editor 通常注册的 GridPlane 材质。

## Validation

- 已通过任务文件的 `git diff --check` 及改动的自动化客户端 `node --check`。
- 首次 Debug 构建发现反射生成宏行号不匹配，恢复宏原行号后重新构建通过。
- `cmake --build --preset build-debug --target TaaGpuAcceptance` 通过。十个视图快照符合预期，D3D12 错误为 0。
- 首次隔离运行缺少 shader 相对 include 依赖。补齐两个 ShaderInterop 头后，复测退出码为 0。
- 证据目录为 `F:/AiluEngine/TestArtifacts/RenderFeatureManagement/M1-20261120`，通过的原生输出位于 `native-retry/stdout.log`。
- M2 原生回归的 12 个视图和注册断言通过，D3D12 错误为 0。第 14 帧首次 Compute Path Tracing 初始化 RayTraceGI，仅初始化一次。
- M2 实际 Editor 在 CommitWorkspace 注入失败后回滚，同 PID 重开并正常退出。Raster 过程中无 RayTraceGI 资源初始化。
  证据目录为 `F:/AiluEngine/TestArtifacts/RenderFeatureManagement/M2-20261120`。
- M3 的 `build-debug` 和 `TaaGpuAcceptance` 目标通过。首轮运行缺少 GridPlane 材质，保留断言与崩溃日志。
- M3 复测通过 13 个 RenderGraph 快照和一个非 RenderGraph 输出帧。D3D12 debug layer 错误为 0。
  确认 Fog 的四个消费者均读取积分 Pass 的写入版本。主视图 DDGI 更新，探针与后续视图仅绑定三个输入，关闭后不更新且无绑定。
  最终原生输出位于 `F:/AiluEngine/TestArtifacts/RenderFeatureManagement/M3-20261120/native-retry/stdout.log`。

## Blockers

当前无阻塞。

## Next Step

本计划的阶段验收已完成。后续可按需补测硬件 DXR、OIDN 和视觉表现。

## Outcomes

M1 通过实际 Pass 与资源发布验收。硬件 DXR、OIDN 执行和 Editor 原生交互单独未测。
M2 通过注册、光追延迟初始化、真实 Editor 挂载和退出验收。
M3 通过真实图资源绑定和兼容路径 smoke。未执行图像差异、硬件 DXR 或 OIDN 验收。
