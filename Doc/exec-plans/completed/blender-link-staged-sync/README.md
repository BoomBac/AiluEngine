# Blender Link 暂存同步与显式资产保存

## Purpose

Full Sync 接收期间不向活动场景逐项提交，成功 End 后在一个主线程 mutation 边界整批接入。资产序列化、源文件复制和数据库落盘从 Sync 路径移到显式 Save Assets。

## Scope / Non-goals

覆盖 Full/Quick Preview、增量更新、Editor 原生按钮和 `blender_link.save_assets` 自动化入口，以及失败/断连、稳定 GUID、资产依赖和生命周期验证。
不修改 Blender 协议或烘焙策略，不做纹理降采样，不改变全量几何传输，不承诺 GPU 完成或跨工程缓存，也不自动保存场景文档。

## Architecture Constraints

- Plugin owner/main thread 准备资源；Scene mutation 只在成功 End 提交，不跨 Tick 持有 mutation scope。
- 使用 `Scene(name, false)` 作为未加入 SceneMgr 的 CPU 暂存 Scene；不缓存整份 725 MB wire，也不对活动场景做 detach/隐藏伪装。
- 内存资产仍通过 AssetSystem Catalog/Registry 保留稳定 GUID、依赖和 residency；新 deferred creation 路径不得调用 handler Save、JSON 或 Mesh sidecar 序列化。
- 显式保存按 Texture → Material → Mesh 依赖顺序执行，保持已发布 GUID；错误报告已保存前缀，保留未完成项以便重试。
- Disconnect/未完成 End 丢弃暂存场景，保留先前已提交结果；场景、工程、source scope 变化拒绝跨域提交。
- 正常增量更新保持即时场景应用，但同样不自动序列化；保存动作必须由用户显式触发。
- 保护既有 dirty changes；不手改 generated code，不新增 singleton。
- 保持 `D:/Downloads/2026-12-15-render-ui-build-dependency-execplan.md` 的窄头边界；编译修复使用合法前声明和 CPP 直接依赖，不恢复重型传递包含，不修改 PCH、preset 或编译参数配置。

## Baseline

2026-12-15 The Shed / Debug / Quick Preview：565.12s 完整同步；material Apply 173.14s、Mesh Apply 143.82s、591 次 GPU Scene 重建累计 142.57s（inclusive，不能相加）。
原始证据：`F:/AiluEngine/TestArtifacts/SP15/analysis.md`。单次诊断运行，OS cache 不受控；不是 Release 或重复同步对照。
当前工作区已有大量与本任务相关及无关的未提交修改，全部作为基线保留。

## Target Outcome

接收中 active Scene 的实体/内容不变；成功 End 后一次提交，增量仍可工作。Sync 不写 BlenderLiveLink 资产文件；Save Assets 按需保存并可重试，场景引用 GUID 不变。

## Relevant Files

- `Plugins/BlenderLiveLink/{Inc,Src}/LiveLinkSession.*`
- `Plugins/BlenderLiveLink/{Inc,Src}/BlenderLiveLinkPlugin.*`, `LiveLinkControl.*`
- `Engine/Inc/Assets/AssetEditor.h`, `Engine/Src/Assets/AssetEditor.cpp`
- `Editor/Src/Widgets/BlenderLinkWindow.cpp`
- `Test/BlenderLiveLinkReuseSmoke.cpp`, `Test/BlenderLinkValidation/`
- `Doc/architecture/{asset-system,plugin-system,scene-ecs}.md`

## Milestones / Milestone Overview

1. M1 设计与 ownership 审查：独立静态验收，无构建。
2. M2 内存注册、暂存提交和显式保存入口：完成静态边界检查并执行 `cmake --build --preset build-debug` 编译链接。
3. M3 运行验证由用户自行完成。原生同步、smoke 和 The Shed 计时未由 Agent 执行。

## Global Rules

遵循 AGENTS.md 的风格、测试产物 F: 专属目录、Debug 构建限制和 milestone gate。UI 遵循 Light/Dark 共享几何、原生控件与语义样式。
阶段计时均注明 inclusive；不将 CPU scope、排队或累计字节当成 GPU 时间、显存占用或净收益。

## Known Follow-ups

纹理预览预算、全量传输的跨会话 diff、额外内存上限/淘汰属于后续任务。完整提交若遭分配/设备异常，不能将 Scene mutation 视为自动事务回滚。
本次 Agent 实现、静态边界检查和 Debug 编译交付完成；M3 运行验收由用户执行，见 `m3-user-validation.md`，不视为已通过。

## Resume Protocol

只读本 README、progress.md 和当前 milestone；先核对当前 diff/运行中任务，再继续。额外细节以 owning source 和任务产物为准。
