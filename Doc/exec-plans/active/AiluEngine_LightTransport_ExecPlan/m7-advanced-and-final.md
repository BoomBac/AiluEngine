# M7 — Final Architecture, Capability and Usage Audit

## Goal

2026-11-27用户明确放行Gate C，并说明“高级玻璃材质cpu版本不用提供支持”。D42保留C未通过/未运行项为已知限制；
D43将原M7的CPU MNEE迁移与solver三端验收移出范围。当前阶段完成已交付基础光传输的最终审计、能力矩阵及使用说明。
保留GPU MNEE与现有基础CPU StandardSurface，不删除已验证实现，不将CPU描述为完整GPU Path Tracer。

## Scope / Non-goals / Architecture Constraints

- 审计共享数学/loop唯一性、CPU无RHI/RDG依赖、快照ownership/revision/稳定ID、GPU ABI、宏清理、shader package及释放边界。
- 明确profile组合、材质/采样/环境限制、原始Fail/NotSupported/Not Run与用户放行的区别；提供真实可运行命令和CPU调用示例。
- 不迁移CPU MNEE/高级焦散solver，不新增嵌套介质/透明阴影，不修复LT-001或放宽数值阈值，不增加通用CLI/服务/能力注册框架。
- GPU entry points、keywords、资源绑定、MNEE hooks和Surfel UI维持当前实现；仅在发现确切审计缺陷时做必要代码修复。

## Baseline / Target Outcome / Relevant Files

实际HEAD仍为`b1fc386c34d97d5f3a5db327aa6b3ac4a8182526`，已有A/B/C和类型统一未提交改动全部保留。
本轮基线核对`LightTransport_TypeMapping_20261127_01/source-checkpoint.json`的50文件hash，验证是否能复用其Debug/13组CPU/Engine/
21shader/package/Compute结果；不重写旧阶段证据。新增证据位于`F:/AiluEngine/TestArtifacts/LightTransport_M7_20261127_01/`。
目标是可审查的有限能力交付，不是完整三端高级材质对等。

- `light_transport/*.hlsli`、`Engine/{Inc,Src}/Render/LightTransport/*`：算法、快照、适配和公共CPU调用。
- `ShaderInteropTypes.h`、`ShaderInterop.h`、`ShaderFeatureInterop.h`：类型映射和GPU布局边界。
- `PathTrace/path_tracer_{core,manifold,compute_backend,dxr_backend}.hlsli`：保留的GPU高级路径。
- `Test/LightTransport*`、`Test/CMakeLists.txt`：独立CPU、数值探针、package与生产验证入口。
- [M7使用与能力说明](m7-usage-and-capabilities.md)、[M7审计结果](m7-results.md)：当前阶段交付。

## Milestones / Current Milestone / Progress

当前M7，以下实施步骤已完成；结果见[m7-results.md](m7-results.md)，独立验收仍Pending。全局执行状态仅维护在`progress.md`。

## Implementation

1. 记录D42/D43、LT-L007完整验收缺口与LT-L008明确CPU排除；同步README、progress和长期架构。
2. 从源码审计共享算法、CPU借用/自有边界及GPU MNEE保留情况；不为“最终清理”创建无证据重构。
3. 核对可复用验证输入hash，执行`cmake --build --preset build-debug`当前checkpoint；仅对新增变化或审计问题补测。
4. 汇总能力矩阵、CPU headless调用/复现、Surfel fill和GPU数值/生产入口；区分API、fixture和Editor可见能力。
5. 保存源码/命令/检查结果，更新结果与下一步；M7独立验收前不归档整个计划。

## Decision Log / Surprises & Discoveries

- D42只放行C推进，不更改测试事实；D43是明确CPU支持范围缩减，不是“CPU MNEE实现完成”。
- MNEE当前只有GPU adapter一套有效实现，CPU没有solver副本；保留该边界符合修订范围，无需创建空CPU MNEE入口。
- CPU settings没有MNEE选项，不能把普通StandardSurface trace当MNEE请求；高级GPU场景的CPU完整对等明确不支持。

## Validation / Acceptance Criteria

- [x] 修订范围明确，CPU高级玻璃/MNEE不支持；GPU单份MNEE与hooks保留，既有LT-001不被误关。
- [x] 基础CPU/shared GPU依赖、ownership/revision/ID、GPU布局、宏、实际package和构建证据审计完成。
- [x] 能力/验证矩阵和操作说明完成；每个历史Not Run/Fail与已知限制继续可追踪，类型别名整理不被当成新HDR验收。
- [x] 保存当前源码hash、实际Debug checkpoint和复用验证的零漂移证据，更新`progress.md` Outcomes。
- [ ] 用户独立验收M7；当前支持DXR和完整原场景/视觉等缺口保持明确，不宣称已运行。

## Known Follow-ups / Outcomes / Resume Protocol

原M7审计后，LT-L005已由[后续支持补充](l005-results.md)实现并验证关闭；LT-001及LT-L001–004/LT-L006–007继续Open。
LT-L008是用户明确排除的CPU能力，不自动创建实现任务。
读README、progress、本文件、M7结果及使用说明恢复；必要时按具体缺口读取原阶段结果，不加载所有历史milestones。
使用新F盘子目录，不覆盖原始失败或将先前GPU执行冒充当前M7执行；支持硬件/完整视觉缺口与本阶段文档审计分别报告。

## Completion

仅当修订scope验收完成才标Complete。D42/D43允许实施本阶段，但不等于用户已验收本阶段最终结果。
最终CPU版本是有限profile的参考算法基础设施，不是高性能实时CPU renderer或完整GPU高级玻璃替代。
