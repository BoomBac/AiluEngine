# M7 — 性能与集成验收

## Purpose / Entry

M6 Passed。在冻结正确性与图像门槛下，测量/约束成本，并完成 Editor/Player、视图与时间重建集成验证。
性能优化不能回退 owner、fence、visibility、局部失效或能量契约。

## Relevant Files / Skills

SurfelGI 各 pass、Renderer extraction、SceneRayTracingProxy、RenderGraph/RHI 调用链（只按证据深入）。
执行 `.agents/skills/ailu-performance-profiling/SKILL.md` 和 render-frame-validation skill；复用现有 benchmark/capture 设施。

## Implementation

1. 先复核 M0 的 CPU/GPU/内存原始基线是否仍可比较，冻结场景、相机、分辨率、布局、前台状态、warm-up、预算与反射模式。
   单次核心开销与两次扩展开销分开；更高质量路径不能伪装成完全同质量 A/B。
2. 对小场景、大活动池、预算过载和动态场景各运行至少三次：记录 CPU extraction/invalidation、各 GI GPU pass、总帧时、内存和更新年龄。
   inclusive CPU 热点不可相加；capture/GBV 负载与性能采样分开。默认仅 Debug 构建，结论明确为 Debug 匹配比较，不推广成 shipping 性能。
3. 对证据排名最高的成本逐个优化；每个实验固定其他条件并跑相应图像/正确性回归，保留失败实验。
   不引入无证据的全局 cache、全池每帧排序或跨 fence 资源复用。
4. 完成集成矩阵：SceneView/GameView 单/双视图、场景切换、resize、开关 GI、camera cut、资源 reload、Editor 退出及 Player 路径。
5. 分别验证 AA off、TAA、DLSS、FSR 的实际可用模式。必须检查真正启用状态，fallback 不等于 SDK 模式通过。
6. 不支持的硬件/SDK 标 BLOCKED 并记录准确条件；所有当前要求的测试完成前，不把整个计划标为完成。

## Validation / Acceptance Criteria

- M0–M6 各自必需回归通过；不得因整合减少测试场景或替换失败阈值。
- 在 M0 可匹配的单次质量/工作量下，GI GPU median 成本 ≤基线的 110%，p95 ≤115%，三次结果完整披露。
  若功能正确性导致配置不可直接匹配，保留原 FAIL/不可比项，先提交明确的替代预算给用户接受，不能事后自定通过。
- 两次模式满足 M6 预先冻结的独立预算；各池/候选/历史内存有上限，至少 3000 帧无单调增长或更新饥饿。
- 动态、双视图、resize/切换/退出的验证无本阶段新增 GPU validation error、device removal 或资源生命周期失败；已知 baseline 单列。
- SR/TAA 不掩盖原始 GI 错误：同时检查 DeferredLighting 输入与最终输出，确认正常 motion/depth/history reset 的域与时序。
- 每个必需模式有实际运行、完整 capture、数值/图像检查及具体视觉验收记录；构建、transport、replay、视觉、性能分别给结论。

## Exit / Final Handoff

更新 progress 的每项 PASS/FAIL/BLOCKED、精确 binary/source SHA、原始证据路径、支持矩阵、实际性能和剩余 Non-goals。
只有全部阶段的必需条件通过，才将整个目录移至 completed；否则保留 active 与具体缺口。
长期 owner/invalidation/time/visibility/energy 架构归入 Doc/architecture，不让它只存在于执行记录。
