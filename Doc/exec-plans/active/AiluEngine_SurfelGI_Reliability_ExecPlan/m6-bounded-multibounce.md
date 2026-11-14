# M6 — 有界两次漫反射

## Purpose / Entry

M5 Passed。为多次颜色串染/较深室内加入明确的两次漫反射能力。
这是功能扩展；保持单次模式可选且默认兼容，不借此扩大到镜面路径、玻璃折射、焦散或无限反射。

## Relevant Files

surfel_lighting.hlsl、gi_ray_lighting.hlsli、共享 surfel query helpers、SurfelGI.h/.cpp、Scene::SurfelGIComponent 配置源 header（若需持久化）。
修改反射前读 reflection-codegen.md；新增 UI 前读 Editor UI 合同。

## Implementation

1. 定义反射阶数与能量域：命中面直接光/发光/天空反射、第一阶 surfel 照度、第二阶反馈的确切含义。
   统一 scene-linear 照度/辐亮度、Lambert albedo/PI 与采样 PDF；相机 pre-exposure 不得进入持久照度池。
2. 上一帧只读第一阶场与本帧写入分离，通过显式 ping-pong/快照和 RG Read/Write 管理。
   第二阶只能读取第一阶贡献，不能读“第一+第二阶总和”再累加，从而偷偷变成无界多次反馈。
3. 把有需要的世界空间查询提取为 Engine shader 共享函数，不能让 ray-trace 路径依赖 Deferred GBuffer 的隐式状态。
   继承 M5 可见性、M1 owner/generation 与 M2 失效域；过期或不可见样本不得进入反馈。
4. 保持 direct environment 的既有 IBL 职责，明确第二阶天空反射路径，防止在直接 IBL 和 GI 中重复计能。
5. 单次/两次切换、场景变化、布局变化和设备资源重建正确失效相应阶的历史；禁用模式不保留无主资源。
6. 在实施前冻结两次模式额外 ray/dispatch/memory/GPU-ms 预算，提供明确可回退的单次模式。
   新持久属性缺省为现有单次行为，验证旧 .almap 和 round trip；正常 codegen，不手改生成代码。

## Validation / Acceptance Criteria

- 单次模式与 M5 基线匹配：固定控制 ROI 的平均 HDR 相对差 ≤1%，无新增反射能量。
- 黑材质/无发光/无光控制无自发增亮；关闭光源后反馈按 M2/M3 响应消退，不保留自激历史。
- 漫反射颜色串染、两次间接照明凹室与白色高反射率夹具：固定参考 ROI 的稳态能量与匹配“两次”参考均值误差 ≤10%。
  参考必须显式限制反射阶数并匹配 sky/material/light，不用任意曝光拟合误差。
- 至少 3000 帧反馈稳定性：无 NaN/Inf、持续能量增长或周期振荡；对材质/灯光变化和移动遮挡仍保持正确失效。
- 一/二次切换、reload、scene switch、resize 无跨代历史和资源泄漏；资产兼容测试和 Debug/shader 检查通过。
- 实测新增成本不超过预先冻结预算；不能以降低公共分辨率或减少 baseline rays 隐藏扩展成本。

## Exit

记录明确反射阶数、能量/单位、分阶历史及失效规则，更新 rendering 架构。
性能上界、参考误差与兼容性均通过后 M6 Passed；否则保留单次模式和失败证据，不宣称完整多次 GI。
