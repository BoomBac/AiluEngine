# Color Grading ExecPlan

## Purpose
为环境风格和 Agent 创作提供轻量 HDR 调色。

## Scope
PostprocessSettings、ToneMapping 融合、Volume Inspector、Automation 和反射序列化。

## Non-goals
3D LUT、局部 Volume 混合、OCIO；按用户要求不构建、不测试、不做视觉验收。

## Architecture Constraints
测光先于调色；曝光只应用一次；沿用现有输出转换；不增加 Pass 或纹理；不手改生成代码。

## Baseline
ToneMapping 已在 Bloom 后应用 exposure / pre-exposure；Volume 和场景/Prefab 文档保存同一个 PostprocessSettings。
工作区存在大量其他任务修改，保持原样。

## Target Outcome
默认关闭且中性；独立 Enable 和 Reset；全部参数可保存和通过 Automation 编辑。

## Relevant Files
- Engine/Inc/Render/PostprocessSettings.h
- Engine/Src/Render/Features/{PostprocessStack,ToneMappingPass}.cpp
- Engine/Res/Shaders/hlsl/PostProcess/{tone_mapping.hlsl,color_grading.hlsli}
- Editor/Src/Inspector/ComponentEditors/PostprocessVolumeComponentEditor.cpp
- Editor/Src/{Automation/AutomationReadModel,Inspector/ComponentInspectorFields}.cpp

## Milestones
M1：一次完整交付设置、算法、编辑入口和说明；源码差异复核后结束，不设运行验收门槛。

## Current Milestone
M1 已完成实现；按用户要求免运行验收。

## Progress
- 已实现 ColorGradingSettings，保留中性默认值并接入 PostprocessSettings。
- 已在 ToneMapping 内融合独立 hlsli，不改变上游测光、Bloom 或输出处理。
- 已实现原生 Inspector、Reset、工具提示及九个 Automation 参数路径。
- 已用现有 AiluHeadTool 生成对应反射和序列化代码。
- 已更新 rendering architecture 和性能工程说明。

## Decision Log
- Bradford LMS 白平衡；相对 Temperature/Tint，不冒充 Kelvin。
- 中灰对数亮度对比度；HDR tonal masks 实现 RGB Lift / Gamma / Gain。
- Grading Gamma 是中间调亮度倍率，不是输出传递函数 Gamma。

## Surprises & Discoveries
缺失字段由现有结构化反序列化保留构造默认值，无需资产版本迁移。
沙箱阻止生成器写入现有 gen.cpp；自动审批通过后，运行同一生成器成功，没有手工编辑生成内容。

## Validation
源码复核和 git diff --check 已完成；AiluHeadTool 生成完成。用户明确无需验收，未构建、运行测试或采图。

## Known Follow-ups
未来可加 LUT 缓存或局部混合；本次不扩展架构。

## Outcomes
实现已交付。细节、预期参数方向及未验证事项见 `Doc/performance/2026/2026-12-16-color-grading.md`。
没有 GPU 性能或实际视觉验收结论；后续需要时单独运行 build-debug 及场景/Prefab 往返和画面验证。

## Resume Protocol
后续扩展先读本文件、rendering architecture 和对应源码；保持其他任务 dirty changes。本文件随完成记录归档。
