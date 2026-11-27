# CPU Jobs 与异步 Surfel 烘焙

## Purpose / Scope

按用户要求使用现有 JobSystem 加速 CPU 追踪，Surfel Fill 提交后返回，通过全局实时进度通知完成。任务跨 Engine 调度、Feature 生命周期、Editor 通知与验证，拆分为小目录。

## Non-goals

不改 GPU 积分算法、JobSystem 框架、Placement 或重建；不提供 CPU 高级玻璃/MNEE；不引入渐进发布或部分点结果。

## Architecture Constraints

- 纯 CPU 串行积分保持独立；显式 Jobs adapter 使用不可变自有 snapshot，worker 不访问 Scene/ECS、Feature、UI 或 GPU。
- 主线程完成 Scene 提取/BVH 准备后提交。每个 leaf 最多 256 samples，完成后续排一个 leaf；无等待子任务的整次烘焙 coordinator。
- 完成通过主线程 dispatcher/显式 Poll 发布；校验 Scene lifetime、EditRevision 和 point revision。发布前遵守既有 render recording 同步。
- Clear/Reset/销毁取消而不 join；worker 持有自有输入。结果事务发布，失败/过期结果不替换上一份完整 lighting。
- 全局 EditorProgressService 接收线程安全采样计数；原生共用进度控件负责两主题显示，完成通知不依赖当前 Inspector。

## Baseline / Target Outcome

此前 Feature 同步执行 FillSurfelReference，Editor 命令等待全部追踪。目标为 accepted/request_id、pending/progress 状态和一次完成通知；同 snapshot/seed/sample range 的串并行结果在原数值容差内一致。

## Relevant Files

- `Engine/*/Render/LightTransport/CpuTransportJobs.*`、`SurfelReferenceFill.*`
- `Engine/*/Render/Features/Surfel/SurfelGI.*`
- `Editor/Src/Inspector/ComponentEditors/SurfelGIComponentEditor.cpp`、`Editor/Src/Automation/AutomationCaptureService.cpp`
- `Test/LightTransportCpuJobsSmoke.cpp`、`LightTransportSurfelReferenceSceneSmoke.cpp`、`LightTransportSurfelEditorAcceptance.mjs`
- `Doc/architecture/light-transport.md`、`threading.md`

## Milestones

| Milestone | 独立验收 |
|---|---|
| M1 | Jobs adapter、异步 Feature/通知/实时进度；串并行数值、生命周期、Debug 构建与固定工作量诊断 |

实现与 Acceptance Criteria 见 [m1-implementation.md](m1-implementation.md)，当前状态见 [progress.md](progress.md)。

## Known Follow-ups

主线程 snapshot/BVH 准备仍同步，不将提交阶段解释为零成本；性能只按仓库允许的 Debug 构建诊断，不据此宣称 Release 或整帧加速。原计划 M7 独立验收及既有 GPU/材质限制保留。

## Resume Protocol

读取本文件、progress 与当前 milestone，再核对源码/diff。证据使用 `F:/AiluEngine/TestArtifacts/LightTransport_AsyncCpu_20261127_01/`，不覆盖此前 L005/M7 报告。
