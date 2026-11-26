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

- [x] 编辑器命令明确触发三种填充模式，同一 32 点 snapshot/hash；真实 Feature 测试逐字段检查位置/法线/ID/order/count。
- [x] Manual/Gradient 导出与解析值一致；CPU 单点与 M3 一致；真实 ECS Placement 的红色溢出比例正确、所有数值有限。
- [x] 连续帧、相机移动、重复上传保持 E；同 seed 重跑一致。Reset/Scene switch/点集修改/失败/4096容量边界通过 CPU 和 Editor command 测试。
- [x] 原始 E 已接入现有 Debug Draw 数据和模式；图像及实际可见效果按 D12 **豁免且未验证**。Deferred 重建入口仍为 user-owned false stub，未修改。
- [x] 实际 `SurfelGIFeature::RebuildStatic -> FillReference` 端到端通过（4 triangles/14 points），另有真实 Editor 项目 32 points/4096 spp 验收。
- [x] 结果、支持范围、数据路径和耗时见 `m4-results.md`；操作见 `m4-editor-guide.md`。原生点击及两主题视觉状态留待人工验证，未声明通过。

2026-11-26：M4 在明确 D12 豁免下通过工程门禁；用户随后明确确认“M4通过”，人工验收完成。保持停止，不进入 M5；既有 GPU 图像和硬件 DXR 未验证记录不变。

## Handoff

用户应能够先写入恒定场/梯度，再填充高 spp CPU 数据，保持相同 Placement 与 Reconstruction，对照未来 GPU integration。后续阶段不得为了优化架构破坏这个工作流。
