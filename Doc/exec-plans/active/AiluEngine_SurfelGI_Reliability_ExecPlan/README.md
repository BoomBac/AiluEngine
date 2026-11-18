# Surfel GI Reliability ExecPlan

## Purpose

逐步修复 Surfel GI 的剩余连续性、动态几何、光照失效、覆盖与收敛问题，再扩展有限多次漫反射并完成性能/集成验收。
本目录描述待实现工作，不代表当前实现已经具备这些能力。

## Scope / Non-goals

范围：M0–M7，按顺序独立验收；保留已完成的斑块修复，以当前源码和封存证据为基线。
不包含：重写 Renderer/RHI、增加全局单例、完整路径追踪/镜面 GI/焦散、任意阶无限反射、默认修改 Engine/Ext。
不修改用户原场景来满足指标；新增验证夹具使用隔离副本。多次反射是 M6 的显式功能扩展，不能混入前期正确性修复。

## Architecture Constraints

- 入口为 Renderer 的 ScenePrimitive / PrimitiveData extraction → SurfelGIFeature → RenderPass / RenderGraph。
  禁止使用旧 RenderObject/VisibilityObject 收集路径，禁止 Engine 依赖 Editor PickPass 或 Inspector。
- CPU 所有权与当前帧 GPU 索引分开：Scene runtime identity、对象 generation、submesh/geometry revision 与 primitive index 不是同一身份。
  不将重排后的数组下标或可复用的裸 entity integer 当作长期 surfel owner。
- Feature 继续拥有 GPU 池；新增表/历史须明确创建、场景切换、失效、帧快照、shutdown 和 fence 退休规则。
  worker/render callback 不能持有可能变化的 ECS 引用；通过现有 extraction/synchronization 位置传递快照。
- M0 SurfelData 为 60 字节；M1 当前实现为 96 字节、candidate 为 72 字节、owner 为 160 字节，均为临时 CPU/HLSL 对应结构。
  M3 当前实现的 lighting record 为 80 字节（M2 封存版本为 64 字节），不能混用二进制/shader。
  扩展时更新双方布局/断言/所有 shader 消费者，不因此修改资产 schema。
  只有新增持久配置才修改反射源 header，并通过正常 codegen 验证缺省值、旧资产和 round trip；不得手改 generated 文件。
- RenderGraph 显式声明所有 import/read/write、跨帧池和查询资源；不能保留临时 Export 借用，不能绕过 fence 复用。
- 新 UI 若确有必要，先读 ui-design-system.md / ui-layout.md，遵守 Light/Dark、原生控件和场景 dirty 契约。

## Baseline

2026-11-08 源码核对：已有渐变半径、全 cascade 重建、覆盖归一化、六 base-cell 最小范围和 256-sample 继承接替。

| 事项 | 证据状态 | 说明 |
| --- | --- | --- |
| 静态场景移动残留 | 已实测 | 同位 RGB RMS 2.6137 → 1.4686，降低 43.8%；旧目标 50% 未通过 |
| 尖锐斑块改善 | 已实测，限给定 ROI/场景 | 配准相邻帧 RMS 0.3174 → 0.1449；最差帧对 2.7165 → 0.3735；暗斑阈值像素 38/94 → 0/0 |
| 动态几何 owner 缺口 | 源码确认，运行症状待复现 | CandidateCommit 写 `_object_id=0`；维护阶段不随对象变换更新锚点 |
| 全池光照 reset | 源码确认，动态质量待测 | CalculateLightingSignature 汇总几何/材质/灯光等变化，触发 Surfel Lighting Reset |
| 首次暴露/帧率问题 | 源码机制确认 | 点从当前 depth/normal 生成；3%/update、32 帧过渡、有限更新预算 |
| 反射阶数 | 源码确认的能力限制 | 命中面直接光/发光/天空反射，无 surfel 场递归传播 |
| 漏光/多视图/性能/SR | 未专项验收 | 不预先写成已复现故障或 PASS |

封存证据：[诊断报告](F:/AiluEngine/TestArtifacts/surfel_blocker_diagnosis_20261108/report.md)、
[修复报告](F:/AiluEngine/TestArtifacts/surfel_continuity_fix_20261108/report.md)。
旧单阶段记录保留在 [surfel-reconstruction-continuity.md](../surfel-reconstruction-continuity.md)，其未通过项由 M0 接管。
不将旧记录移入 completed 或追认 Passed。本目录 progress.md 是后续执行状态的唯一入口。

## Target Outcome

1. 关闭旧静态连续性验收缺口，保持小尺度间接光细节和现有暗斑改善。
2. 动态点可靠跟随/失效，对象删除、ID 复用、变形和场景切换不留下旧几何贡献。
3. 局部变化不无差别清空整个光照池；连续变化有有限历史和可测响应时间。
4. 时间行为、预算公平性、新暴露覆盖和多视图语义明确且可验证。
5. 降低薄墙/边缘漏光和过度平滑，提供有能量边界的两次漫反射模式。
6. 在固定场景/配置下提供正确性、视觉、GPU 成本和集成证据，各项结果分别报告。

## Relevant Files

- Engine/Inc/Render/Features/SurfelGI.h；Engine/Src/Render/Features/SurfelGI.cpp
- Engine/Res/Shaders/hlsl/{surfel_common.hlsli,deferred_lighting.hlsl,surfel_disk.hlsl}
- Engine/Res/Shaders/hlsl/Compute/surfel_placement.hlsl；ray_trace/{surfel_lighting.hlsl,gi_ray_lighting.hlsli,ray_surface.hlsli}
- Engine/Inc/Render/{RenderingData.h,ShaderInterop.h}；Engine/Src/Render/{Renderer.cpp,RenderPipeline.cpp}
- Engine/Inc/Render/RayTracing/SceneRayTracingProxy.h；Engine/Src/Render/RayTracing/SceneRayTracingProxy.cpp
- Engine/Inc/Scene/{Scene.h,Entity.h,Component.h}；实际 extraction/skinning 调用链
- Test/TaaEditorAcceptanceClient.mjs；Test/AnalyzeTaaSceneAcceptance.py；现有 Surfel 验证 artifacts
- Test/SurfelVisibilityGpuAcceptance.cpp；Test/PrepareSurfelSingleCompatibility.py；Test/AnalyzeSurfelSingleCompatibility.py
- [rendering](../../../architecture/rendering.md)、[render-graph](../../../architecture/render-graph.md)、
  [scene-ecs](../../../architecture/scene-ecs.md)、[threading](../../../architecture/threading.md)

## Milestones / Milestone Overview

| 阶段 | 交付物 | 门槛 / 依赖 |
| --- | --- | --- |
| [M0](m0-static-continuity.md) | 静态连续性遗留验收、可重复基线 | Passed；2026-11-08，限定固定场景/路径 |
| [M1](m1-surface-ownership.md) | 动态几何归属、锚点与失效 | Passed；2026-11-08，验证范围见 progress |
| [M2](m2-lighting-invalidation.md) | 局部失效、连续光照响应 | Passed；2026-11-08，范围及噪声边界见 progress |
| [M3](m3-time-and-budget.md) | 时间一致的过渡、预算调度与公平性 | Passed；2026-11-11，真实三帧率、预算与 M0–M2 回归闭合 |
| [M4](m4-coverage-and-views.md) | 新暴露覆盖、多视图生命周期 | Partial；核心覆盖通过，120 Hz 几何与补充证据未闭合 |
| [M5](m5-visibility-and-detail.md) | 遮挡感知重建、细节与漏光控制 | Passed；2026-11-14，限定冻结gate与有界退化范围 |
| [M6](m6-bounded-multibounce.md) | 有界两次漫反射、稳定能量传播 | Passed；2026-11-17，同输入native HDR对照0%，原two/资源/预算gate通过 |
| [M7](m7-performance-and-integration.md) | 性能预算与集成验收、最终交付 | M6 Passed |

## Global Rules

- 一次实现、测试、记录一个完整 milestone；内部步骤不是独立交付阶段。前一阶段未 Passed，不实现后一阶段；用户明确放行时记录 WAIVED_BY_USER，并保留原技术状态/失败证据。
  Passed 必须有全部必需证据；使用 NotStarted / InProgress / Partial / Blocked / Passed，并在验证条目区分 FAIL / EXPECTED_FAIL / BASELINE / BLOCKED。
- 不降低阈值、换 ROI、提高曝光、改变 spacing 或扩大模糊来掩盖失败。确需变更验收条件时先记录理由并获得用户明确接受；之前仍为 Partial。
- 默认构建只用 `cmake --build --preset build-debug`；先最小相关检查，再 Debug 构建，再任务所需 runtime。
  仅构建不能证明图像、时序或性能正确；Test executable 的真实退出码也必须成功。
- 渲染验证执行 `.agents/skills/ailu-render-frame-validation/SKILL.md`；M7 性能工作执行 performance-profiling skill。
  采集连续帧并检查 engine_frame 与相机观测；移动 ROI 必须配准。截图运输完成不等于视觉 PASS。
- 使用 `F:/AiluEngine/TestArtifacts/surfel_reliability/<milestone>/<unique-run>/`，保存源码/二进制 SHA、配置、原始 manifest、日志与分析脚本。
  保留旧失败实验；隔离项目/运行目录；finally 恢复 runtime 属性/相机，关闭仅本任务创建的进程，不保存测试改动到原场景。
- 保护已有 dirty work；文档只记录关键失败和结论，不复制整段构建日志。架构变化完成后同步对应 architecture 文档。
- 新工具优先复用现有自动化/反射；不为测试单独反射新 owner，不增加全局测试状态，不使用生成图片。
- 任何 TBD 的数值预算必须在相关阶段开始、结果产生之前通过基线测量冻结；冻结前不能判定该阶段 Passed。

## Current Milestone / Progress / Decision Log / Validation

见 [progress.md](progress.md)。M0–M3已完成；M4 Partial且用户放行其M5 entry。2026-11-14 M5 v12完成原门槛与指定回归：完整HDR0.529842%/0.335382%，冻结order0%；当前gate为限定夹具/有界退化范围Passed。ROI外条带、unsupported布局/负缩放及性能范围明确保留；M4原120Hz FAIL未改，M6于2026-11-17完成原two/稳定性/资源/预算与修复后的同输入native single/M5对照，限定scope Passed；原独立population FAIL保留，M7未开始。

## Known Follow-ups

全路径追踪、镜面/折射间接光、焦散和任意多次反射不在本计划内。M6 只承担有界两次漫反射。
未复现的风险仍需建立失败用例；SDK/设备不支持的必需测试标 BLOCKED，不能自动换成 PASS。

## Outcomes

M0 已完成：局部梯度重建与独立显示照度滤波通过固定静态回归，详见 progress.md。M1 动态几何归属、M2 光照失效与有限历史已通过；M3 Passed（真实 30/60/120 Hz、预算与固定回归通过），M4 Partial（进入 M5 门槛 WAIVED_BY_USER），M5 Passed（限定冻结gate/有界退化范围），M6 Passed（有界two与同输入native compatibility、原门槛/预算范围；旧FAIL保留），M7尚未实施，整个计划仍active。
所有阶段 Passed 后再将整个目录移至 completed；稳定设计归入 architecture。

## Resume Protocol

读取仓库 AGENTS.md → 本 README → progress.md → 当前 mX 文件 → 涉及的 architecture → 当前源码/调用者/git diff。
默认不读其他 mX；明确依赖时按引用读取。核对旧证据适用的二进制、场景和配置，先完成当前阶段，再在验收门槛处交付。
