# Directional PCSS sampling budget

## Purpose / Scope / Non-goals

在保留逐像素去相关和大半影画质的条件下降低 64+128 的默认采样成本。
比较 16+32、32+32、32+64，以已捕获的 64+128 为画质对照。不新增时序系统、纹理、UI 或 CPU ABI。

## Architecture Constraints / Baseline

遵循现有正交级联、太阳角半径、接收面校正和 PCF/PCSS 静态选择。
现有上限 192 次逻辑采样，不是实际 GPU 时间。保留其它 dirty changes，测试参数和源 shader 切换必须恢复。

## Target Outcome / Relevant Files

默认预算降至不超过 64，或依据实际图像说明为何需要更多；保留高质量静态宏覆盖。
源码：`Engine/Res/Shaders/hlsl/shadow.hlsli`；架构：`Doc/architecture/rendering.md`。
证据：`F:/AiluEngine/TestArtifacts/pcss-budget-20261216-01/`。
Highcourt 场景和 Debug Editor 复用上一阶段相同显式路径与原始相机。

## Milestones / Current Milestone

单阶段：增加静态预算宏、候选对照、选择默认预算、最终编译构建和记录。
验收：默认预算不再依赖 192 次采样；指定场景大半影无成排重复轮廓；明确噪声/半影偏差和成本证据等级。
当前：完成；默认选定 32+32。

## Progress

- [x] 读取架构、上阶段执行记录和 profiling/capture 技能。
- [x] 添加静态采样预算宏，暂定默认 32+32。
- [x] 同视角三种太阳角候选对照，确认可用计时接口的归因限制。
- [x] 确定预算、编译构建、文档和恢复检查。

## Decision Log

保留逐像素独立旋转，单独比较采样预算，不把增加采样和去相关的收益混在一起。
当前用户指定 Debug 环境用于筛选和诊断，不把它当成 Release 性能提升验收。
最终默认 32+32；16+32 的大半影低频差异更大，不作为默认，32+64 保留静态质量覆盖。

## Surprises & Discoveries / Validation

现有 Automation 无 PCSS 独立 GPU 计时；DIRECT submission interval 包含队列间隙，不作为 shader busy。
未额外启动 PIX/Release 矩阵；只记录最大逻辑采样预算和 DXIL 体积下降，不宣称实际帧时间加速。

验证：默认 PCF/PCSS、两种深度约定、前向/延迟共 8 个 shader 编译组合通过；三个预算候选编译通过；非法预算按预期拒绝。
`cmake --build --preset build-debug` 通过。Highcourt 同相机 1408×832，0.265°/3°/5° AA Off 各 4 帧，5° TAA 各 8 帧，
三档共 12 组均捕获完成并通过按 capture_index 排序后的帧连续性检查。
图像检查确认未恢复旧版成排轮廓；低预算在无 AA 时有更多颗粒，TAA 下可接受。未新增运动验收。
各轮太阳角、相机、AA/SR 已恢复，未保存场景，测试进程已关闭，源 shader 恢复为无临时前缀的默认版本。

## Known Follow-ups / Outcomes

完成。最大逻辑采样预算 192→64（-66.7%）；同设置 DeferredLightingPSMain DXIL 111,796→68,372 字节。
证据、指标及限制见 `Doc/performance/2026/2026-12-16-directional-pcss-budget.md`。
Known Follow-ups：实际 GPU busy/Release 吞吐与低预算下的广泛运动表现尚未测量。

## Resume Protocol

读取本文、shadow.hlsli、任务证据的候选日志；恢复任何临时 shader 后再继续。
只关闭本任务启动的 Editor，恢复太阳角和相机，不保存测试场景。
