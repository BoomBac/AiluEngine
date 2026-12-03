# Codebase hygiene follow-up

> M1、[M2 注册所有权](m2-resource-registration.md)、[M3 物理描述 owner/telemetry](m3-physical-owners.md) 与 [M4 pool 与旧物理桥退役](m4-pools-physical-bridge-retirement.md) 已通过其阶段验证；[M5 Editor 职责与头依赖清理](m5-editor-modules-and-headers.md) 的实现与自动验证完成，待用户交互验收。

## Purpose
继续审计整改，先闭环上一轮预览/线框限制，并推进 P2 的跨文件协同迁移。

## Scope
外部纹理统一解码；内置资产依赖枚举和 Shader 拼写；ResourceMgr 注册所有权；Player benchmark manifest 路径；RHI 物理描述和 Editor 单体拆分。

## Non-goals
不推送、不覆盖其他任务修改、不改第三方源码、不把运行截图传输等同视觉验收。不改变未核实的资产 ABI 或 GPU fence 语义。

## Architecture Constraints
保持 SDK-free RHI Types；运行时资源与持久资产的 owner 明确；生成代码由正常构建更新；资产、引擎和工具迁移同批交付。
仅 Debug 构建，阶段内先集中改动和静态验证。Editor 两主题保持共同交互几何。

## Baseline
交接记录的历史基线为 0ea5818b；M1 历史二进制曾嵌入 sourceRevision=6f2905034950ce92121eac8787ffa233c5666f38、sourceDirty=unknown。
后续恢复已通过独立对象缓存完成 Git 核对：当前 HEAD=0ea5818b，完整 diff --check 与负责入口 diff 审阅通过；原云端 pack 仍待同步。
不推断此前二进制所嵌 revision 差异的归属。本聊天未执行提交或推送。上一轮结果见 ../../completed/codebase-hygiene/validation.md。
M4 当前源码为 master / 0ea5818b dirty；两轮测试二进制身份与最后 metadata-only 重建的边界见 M4 验收记录及 acceptance.json。
本轮不重复提交已有工作；不把当前全部 dirty 文件视为本任务所有。2026-12-02 开始继续。

## Target Outcome
逐阶段关闭有当前证据支持的审计项，每阶段完成静态、Debug 和必要运行验证，明确剩余项。

## Relevant Files
Codebase_Hygiene_Audit.md；Doc/architecture/{asset-system,native-sdk,rendering,rhi-dx12,texture-sampling,reflection-codegen}.md；
Engine/{Inc,Src}/{Assets,Framework,Render,RHI}；Editor/Src/{Animation,Render,Widgets}；Tools/AiluShaderTools；Test/{E2eBenchmark,ProbePlayerBenchmark,NativeSdkConsumer}。

## Milestone Overview
- M1：外部纹理解码、资产/Shader 迁移、benchmark 收敛；闭环预览和线框。细节见 m1-coordinated-migrations.md。
- M2：ResourceMgr 注册所有权与调用端协同迁移，前置 M1 通过后细化。
- M3：物理描述收敛的 default view/counter owner 与 telemetry，前置 M2 通过后细化。
- M4：FrameResource/RenderGraph/temporary RT pool canonical request 与旧物理桥退役，已通过。
- M5：EditorApp、EditorLayer、DockManager 职责拆分与 UITheme/头依赖清理，实现、Debug 和 12 项非交互回归通过；Texture3D authoring 兼容回归修复通过实际创建/上传检查，交互验证由用户完成。

## Global Rules
直接 master；每 milestone 独立验收；源证据优先于审计结论。M1/M2 历史产物 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261202-02/；
M3 产物 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m3/；M4 产物 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m4/；
M5 产物 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m5/。

## Known Follow-ups
UITheme 序列化 maps/活跃 UIStyles 类型、CommandBuffer Pimpl 和 IParser 传递的重头依赖保留当前边界。
M5 的 Launcher/Dock/Common/双主题交互由用户自行验收；未反馈前保持 active，不将实现/编译通过等同整阶段验收。

## Resume Protocol
只先读 README、progress、当前 milestone；核对工作区和代理状态。上一轮报告保留历史，不覆盖失败证据。
