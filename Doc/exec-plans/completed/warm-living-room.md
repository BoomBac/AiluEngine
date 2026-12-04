# Warm Living Room — Sunroom Stories

## Purpose
使用 Kenney Furniture Kit 与公开 Editor Automation 独立创作可保存、可重开的温馨客厅，交付真实渲染、过程记录与可重放 Recipe。

## Scope
导入家具；规划休息、阅读、储物与自然采光；配置材质、灯光、相机和后处理；检查比例、方向、接触与动线；保存、重开和交付。

## Non-goals
场景创作不修改引擎源码、不直接写场景序列化文件、不使用 Blender、不新增引擎功能、不生成图片。
用户中途明确要求的 FBX AABB 修复是独立授权工作，见 completed/fbx-submesh-bounds.md。

## Architecture Constraints
所有资产导入和场景修改通过运行 Editor 的公开接口；外部脚本只编排 RPC。
素材 URI 为 project://AI Content/Kenney_Furniture_Kit，当前项目资产根实际为 Assets。
临时与验证产物在 F:/AiluEngine/TestArtifacts/warm_living_room_20261203；保留其他任务已有 dirty changes。
项目会话文件可能被同项目另一个实例覆盖，重放时显式指定目标管道，不盲信单一会话文件。

## Baseline
2026-12-03 Asia/Hong_Kong；项目 F:/AiluEngine/AiluTestProj；原 empty 场景 7 实体、revision 15，初始 Editor PID 43252。
原实例仅授予只读自动化，用户保存并授权重启。最终采用经过独立包围盒回归验证的配套 Editor，PID 47052。

## Target Outcome
暖木、奶油白、鼠尾草绿的完整客厅；四个功能区域可见；首次完整截图及最终全景、俯视、近景、细节；重开状态正确保留。

## Relevant Files
- Tools/SceneRecipes/warm_living_room/README.md：完整交付说明、失败恢复、统计与证据索引。
- Tools/SceneRecipes/warm_living_room/scene_recipe.json、replay.mjs：最终公开接口重放数据与执行器。
- Tools/SceneRecipes/warm_living_room/validate.mjs、verify_replay.mjs、layout_audit.mjs：正式场景与重放验证。
- project://AI Content/SunroomStories/SunroomStories.almap：正式场景。
- F:/AiluEngine/TestArtifacts/warm_living_room_20261203/：截图、快照、RPC 日志、尺寸与 Token 统计。

## Milestones
1. M1 导入与量纲核验：35 个选用 FBX、5 个 Combined 版本，137 注册资产，核心 local bounds 可查询。
2. M2 完整搭建：98 实体首次完整截图保留，四个功能区域可见。
3. M3 迭代与验收：125 实体最终场景，五个最终相机视图，保存重开和完整 Recipe 重放验证。

## Current Milestone
M1–M3 均完成。最终正式场景已重新打开，Editor 保留全景视角。

## Progress
- 137 个导入资产文档（48 Mesh / 89 Material）及 15 个专属材质已持久化。
- M2 首次完整捕获为 01_first_complete.png（1600×1000），未被后续截图覆盖。
- 完成阅读角、储物、植物、收音机、组合画作、茶托咖啡、窗帘和软装配色迭代。
- 修正书架支撑、书本朝向、基座/地板共面、边柜重叠和茶几/椅子间隙；最终几何审计留存。
- 保存并切换 empty 后重开正式场景；125 实体属性无差异、83 资产 GUID 保留、58 材质值一致。
- 114 网格实体 bounds 有效，无 fallback 材质；最终五张 1920×1200 实际捕获均已观察。
- 最终 Recipe 在独立诊断场景重建 125 实体，全部组件属性一致（忽略新 Persistent GUID），渲染检查通过；随后再次打开正式场景。

## Decision Log
- 使用运行时 schema，不以当前 checkout 的旧接口推测 Editor 能力。
- 逐个 FBX 导入；5 个拆分模型另用 Combined 导入，以便可靠组合。
- 采用开放剖面构图与低多边形平色风格，保留中央与前景活动空间。
- 使用已有 cylinder / torus 补足窗帘和杯子；不新增模型制作工具或引擎功能。
- 使用 persistent camera 捕获避免编辑器网格/图标；近裁面改为 0.05。
- 精确最终重建使用快照导出的公开命令 Recipe；只写 runtime schema 明确 editable 的字段。

## Surprises & Discoveries
- 全目录 combined 导入中断原因未确立；逐模型导入成功。
- 原地毯包围盒缺失会导致渲染越界；导入/bounds 查询成功不能替代实际渲染验证。用户随后授权的独立修复已通过回归。
- 本地审批曾连续 403，用户恢复后重试；当前主工作区无关 atomic 编译错误与隔离 Debug 通过分开报告。
- 项目 editor_session 被另一实例覆盖，引起 entity_not_found / ENOENT；显式固定原存活管道后恢复。
- 地板条带最初误判阴影问题；实际是基座和木板顶面共面。将基座顶面移至 -0.04 后消除。
- inspect 返回部分只读属性，不能无过滤重放；Recipe 首次失败后按 schema 过滤，实际重放通过。
- Computer Use 查看未获批准，未进行 UI 操作；全部创作经公开 Automation 完成。

## Validation
- 正式场景 GUID 1f0b3088-8d4d-4055-b73e-d7b42c71e387，最终 edit revision 510。
- reopen_result.json：125 entities、114 mesh entities、25 unique meshes、58 unique materials；changed_entities/invalid_bounds/unresolved_material_slots 均为空。
- layout_audit.json：沙发与茶几间隙约 0.458 米；会客椅与茶几约 0.500 米；两个柜子约 0.062 米；核心落地底部 y=0。
- replay_result.json：125 实体，全部组件属性与正式场景相同，仅新 GUID 不同。
- 五个最终视角原生捕获完成并逐张观察；PNG 未做后期修图。
- 公开 RPC 记录、失败恢复、阶段时间与可获取 Token 计量见 README.md 与 metrics.json。
- 当前恢复创作阶段未再修改引擎或执行无关构建；独立修复的 Debug 层级见其单独计划。

## Known Follow-ups
窗帘为几何组合、杯子无真实内壁、未制作室外环境；剖面陈列风格保留。没有角色碰撞/导航或长时间时序稳定性验收。
重放需要保留当前导入素材与保存材质，并确认实际运行实例的管道。旧 repro_* 脚本会复现崩溃，不属于正常搭建流程。

## Outcomes
原始七项交付均已保存：正式场景/资产、首次截图、最终五视图、设计结果、工具与失败恢复、能力替代、耗时/调用/实体/资产/Token 统计及可实际重放 Recipe。
当前 Editor 保留正式客厅，未提交或推送代码。

## Resume Protocol
后续首先读本文件和 Recipe README，核对 editor_final_state.json 与实际 editor.get_state；不要重导入或覆盖原场景。
需要重建时运行 replay.mjs 的只读预检，再使用 --apply 指定新的 scene_path。不得将失败诊断脚本当作正常 Recipe。
