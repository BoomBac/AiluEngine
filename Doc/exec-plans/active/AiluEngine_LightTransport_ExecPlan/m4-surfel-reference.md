# M4 — CPU Reference Surfel Fill (User Checkpoint)

## Goal

让用户对已经固定放置的 Surfel 手动填充/计算辐照度，而无需 GPU Surfel Integration Pass。重建实验只更换 lighting data，点集、几何、参数保持一致。

## Implementation

1. 检查当前 `SurfelGIFeature`, `SurfelDebugSource`, `SurfelDebugData` 以及独立 CPU Placement 任务的结果接口。优先复用 `SetPoints`, `Points`, `UploadIfDirty` 和已有 Inspector。若 Placement 尚未合入，使用现有手动点集或 deterministic fixture 先完成本阶段的 reference fill 功能；实际 Placement 端到端验收在合入后才算通过，不修改其算法/文件抢占并行任务。
2. 明确 data owner：选择固定 CPU 点集，记录 point revision、稳定 ID、positions/normals、count、scene/lighting revision。通过显式按钮/命令触发 CPU snapshot/build 与积分，不按帧执行。不要求新建 job system；初版可同步在合适线程的显式操作中执行，小规模预算、耗时可见；若已有任务机制可复用，则结果发布前检查 revisions，不读 mutable scene。取消/场景变动/无效参数/失败时保留旧完整数据，不发布半成品或混合版本。
3. 提供最小模式：
   - `ManualConstant`：用户设置线性 RGB irradiance（默认 1,1,1）。
   - `AnalyticGradient`：显式定义 axis、scale、offset（世界坐标函数，保证 fixture 非负）；导出可重建的解析配置。
   - `CpuReference`：M3 `SingleBounceIndirect`，可配置 samples/surfel（默认 4096，可降低快速预览）、seed、明确的 profile/积分类型、rebuild/reset。Direct/Full 等尚未支持模式不提供或禁用并解释。
   - 可选只填充选定 Surfel（按稳定 ID）与导出单点 trace，便于断点诊断；批量完整填充是必需。
4. 按原顺序更新 `_irradiance`、`_sample_count`（真实 CPU 累计值）。Manual/Analytic 标记为人工来源，sample count=0 或使用已有明确 sentinel/元数据，不能伪造已追踪样本。来源/积分模式、scene/point revision 在 CPU 侧记录，不为此随意改变 GPU layout。切换模式或 revision 时 reset 历史；如果现有 GPU integration 存在，reference mode 必须禁止其覆盖这些值（复用现有开关）。不要实现新的 GPU integration。
5. 通过原有线程/RDG/RHI 合法数据上传，检查 `kMaxDebugSurfels = 4096` 的实际限制；超容量显式拒绝或使用现有正确扩容路径，不静默截断/重排、不因填充扩大通用预算。容量调整若必要须最小且有独立测试。任何变更不依赖 GBuffer；不新增插值/重建或修改显示物理量语义。
6. 增加可复用导出：CSV/JSON 或已有 Debug 导出格式，最小字段 stable id、position、normal、irradiance RGB、sample_count、mode、scene/point revision、seed、settings。记录总耗时、点数、sample count、min/max、nonfinite/error count；文件格式仅用于 debug，不新增资产系统。

## Validation / Acceptance Criteria

- [ ] 编辑器中明确触发三种填充模式，使用同一静态点集；位置/法线/稳定 ID/数量在填充前后完全相同（记录 hash 或逐字段验证）。
- [ ] ManualConstant/AnalyticGradient 导出值与解析值一致；CPU Reference 单点结果与 M3 harness 一致；真实 scene 静态点集（或明确标注 fixture）具有合理色溢且无非有限值。
- [ ] 连续帧、相机移动、重复上传不改变 CPU 填充结果；同 snapshot+seed 重跑复现；Reset/切换场景/模式、点集修改、失败及容量上限行为正确，无 GPU 覆盖。
- [ ] 现有 Debug Draw 可看到原始 irradiance；如果已有重建流程可消费同一数据，提供使用说明与 A/B 观察，但不修改重建且不以最终平滑作为本任务验收（圆盘本身 Debug Draw 不代表重建结果）。
- [ ] CPU Placement 实际端到端验证通过后，M4 标为 Pass；若未合入，明确标为 fixture 子验收完成、端到端 blocker，按 README 门禁处理。
- [ ] 输出用户操作步骤、支持场景、截图/数据路径、已知限制、耗时与 test result。提供稳定 checkpoint，不需要 M5-M7 才能使用。

## Handoff

用户应能够先写入恒定场/梯度，再填充高 spp CPU 数据，保持相同 Placement 与 Reconstruction，对照未来 GPU integration。后续阶段不得为了优化架构破坏这个工作流。
