# Blender Link 控制窗口

## Purpose / Scope
用户要求独立Editor窗口（Window / Plugins / BlenderLink），连接Blender后待命，提供Analyze/Sync按钮。Analyze展示真实网格→材质槽→纹理树及当前导出路径的bake标记/原因；Sync显式启动现有FullSync。

## Non-goals
不实施此前72材质白名单/AO shader/烘焙缓存方案，不降低分辨率，不改变正常持久化、材质还原、Begin/End或prune规则。不自动同步、不在分析时烘焙/导出像素/写资产，不操作用户已有Blender窗口。原Performance计划M3未验收状态不变，本任务不是M4。

## Architecture Constraints
Editor持有原生DockWindow，经已有Plugin Automation桥访问插件，无Editor反向依赖、无插件Widget/回调跨卸载。插件owner线程持有控制/分析状态，socket worker仅传输/排队；Blender bpy分析与同步仍主线程。控制/分析消息为protocol v1可选feature，旧传输和显式sender fixture保持现有能力。所有新队列、请求、分析字节/行数有界。

## Baseline / Target Outcome
当前add-on timer会在连接或切scene时自动FullSync，dirty flush也未以显式初次同步为门槛；Engine插件只有服务与FullSync进度，无窗口。现有AgentDock证明Editor core-owned窗口+插件Automation动态注册/卸载模式可复用。
目标：连接→Idle；Analyze仅查询；Sync才生成/导入。断连/重连/切scene清同步授权，分析失败/截断/过期不显示成完整结果，忙碌/不支持连接时按钮有真实禁用状态。

## Relevant Files
`Tools/Blender/ailu_live_link/{addon,connection,protocol,material_bake,mesh_sync}.py`及新analysis模块；`Plugins/BlenderLiveLink/{Inc,Src}`；Editor `Widgets/BlenderLinkWindow`、EditorLayer菜单、AutomationService/AgentDock模式；`Doc/architecture/{plugin-system,ui-design-system,ui-layout,threading}.md`。

## Milestones / Milestone Overview
本次跨三个subsystem，但只有一个整体可验收里程碑：`m0-control-window.md`。集中实现与轻量测试，最后一次必要Debug整合构建及隔离native/UI验收；不按子步骤反复编译。

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes
见`progress.md`。

## 全局规则 / Known Follow-ups
保持已有dirty和Performance证据。所有产物写`F:/AiluEngine/TestArtifacts/blender-link-control/`；复用现有runner锁/owned进程/配置恢复。默认只用build-debug，生成反射代码由正常build流程产出。遵循B1 Light/Dark相同布局、原生TreeView/按钮/语义样式，不用假状态或截图覆盖层。大场景sync取消/可抢占bake不在此次范围；分析的bake标记描述当前导出路径，不等于通用Blender shader完全等价认证。

## Resume Protocol
compact后读本README、progress、当前m0，检查实际diff/文件ownership/运行session，先收尾已有命令再继续。不重复Performance M3或Shed整景长烘焙；只在本任务明确验收后完成。
