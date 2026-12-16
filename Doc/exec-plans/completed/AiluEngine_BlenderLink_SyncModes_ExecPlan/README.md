# Blender Link 同步模式

## Purpose / Scope

Sync提供Quick Preview（快速预览）与Full Transfer（完整传输）。Preview不进行材质烘焙、atlas准备或非必要通道像素生产；按用户后续修正保留World烘焙，只发送可用常量/源纹理的近似材质；Full保留当前完整导出与持久化。首次显式同步后，增量沿用本次成功发送的模式。

## Non-goals

不实施保真直传分类器重构、材质身份复用、Scene/资产持久化重构或Performance M4。不重跑The Shed完整烘焙。不通过降低默认分辨率改变Full质量。Preview明确不保证视觉还原。

## Architecture Constraints

Editor拥有原生窗口，通过现有Automation访问插件；协议v1新增独立可选feature `sync_modes_v1`，只有协商成功才允许Engine请求preview，防止旧addon忽略mode后烘焙。旧manual_control_v1仍支持full。Blender主线程拥有导出与模式状态；模式只作用于一次export scope并由connection记住，分析仍使用完整路由，不能改源材质自定义属性来实现模式。
模式切换需新FullSync，按既有Begin/End/Apply/prune/持久化工作。缓存/identity/UV与World不能跨模式沿用错误数据。Full默认不变；断线、重连、切scene仍清首次同步授权。

## Baseline / Target Outcome

控制窗口及The Shed Analyze已验收。Shed04得到1081网格/原型、1289材质槽引用（1275 Bake）、9304树行；只读分析1.3523s。现Sync没有传输策略选择，复杂材质/World仍进入烘焙。
目标：用户显式选择Preview后，全量与后续材质/几何编辑都零材质bake，World仍走原环境光/背景烘焙；选择Full后恢复原有完整路径，默认2048及资产持久化不变。选择控件仅决定下次Sync，不能偷偷切换正在运行的增量模式。

## Relevant Files

`Tools/Blender/ailu_live_link/{addon,connection,protocol,material_bake,material_sync,mesh_sync,object_sync,dirty_tracker,world_sync}.py`；插件`LiveLinkControl`、`LiveLinkServer`和Plugin Automation；`Editor/Src/Widgets/BlenderLinkWindow.cpp`；model/Python/native验证设施。长期合同见`Doc/architecture/plugin-system.md`与UI设计/布局文档。

## Milestones / Milestone Overview

一个完整可验收阶段M0，详见`m0-sync-modes.md`。Python、C++与UI集中编辑并先轻量检查；冻结后一次必要build-debug及隔离native验收。异常修复后只重建/复验受影响部分。

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes

见`progress.md`。

## Known Follow-ups

Preview选择哪些复杂节点近似不构成完整还原承诺。真实材质直传保真优化、长bake取消及极窄Dock布局另议。不得将Preview性能与Full的保真工作量混为等价加速。

## Resume Protocol

读本README、progress和m0，检查实际dirty与已有运行session，先收尾命令。不得覆盖既有Performance/ControlWindow/用户其它dirty；产物全部`F:/AiluEngine/TestArtifacts/blender-link-sync-modes/`。只关闭owned Editor/Blender，恢复共享文件。当前阶段未通过不推进其它性能阶段。
