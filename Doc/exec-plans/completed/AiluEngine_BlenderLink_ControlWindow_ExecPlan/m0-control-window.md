# M0 — 手动控制和真实分析树

## Purpose / Scope / Non-goals
完整交付README描述的控制窗口。复用当前同步和烘焙判定，不实施保真/性能优化，不自动导出。

## Contract
- 可选feature `manual_control_v1`；v1 header和原消息不变。
- Engine→Blender type40 `ControlRequest`: `{request_id, action:"analyze"|"sync"}`，request_id为新UUID。小型发送有界，不能在main thread阻塞socket，worker串行写ACK/pong/control；断连丢旧epoch请求。
- Blender→Engine type41 `AnalysisBegin`: `{request_id,scene_name,source_path}`；type42 `AnalysisChunk`: `{request_id,index,objects:[...]}`；type43 `AnalysisEnd`: `{request_id,status:"completed"|"failed",message?}`；type44 `ControlResult`: `{request_id,action,status:"started"|"export_complete"|"failed",message?}`。
- object为`{id,name,mesh_name,instance_count,materials:[{slot,id,name,bake_status:"bake"|"direct"|"unknown",reason,textures:[{name,path,usage,kind:"source"|"planned",exists?}]}]}`。来源图/路径和计划烘焙输出区分；planned不得伪称已存在。只传元数据，不传pixels/mesh buffer，不Get/修复持久GUID。
- 正常同帧主线程分析使用实际eval sparse slots/OBJECT override和现有requires_bake_for_object，理由标当前路线；包含实例原型/instance count而不展开2.8万相同实例行。遇未知显示unknown/错误，不误报direct。
- 分块连续index，从0开始；仅对应active request的完整End提交可见结果。单chunk<=1MiB，总元数据<=64MiB、对象<=50k、总树行<=200k、字符串长度有限；超过明确失败。重连/新请求/失败清旧pending，超时可重试；busy时拒重复请求。
- 新addon timer连接/重连/切scene不FullSync，也不flush增量。收到显式Sync或用户Blender FullSync操作才同步；成功后mark_synced，才启增量。controls仅enqueue，绝不从poll/send递归执行bpy工作。
- Sync Begin可选`request_id`关联；UI只有实际Engine End applied成功才显示完成。sender `export_complete`不是Engine完成证据。

## Editor ↔ Plugin Automation
插件注册并在卸载前由现有owner scope移除：
- `blender_link.status` ReadOnly：`{connected,control_supported,state,revision,analysis_revision,scene_name,mesh_count,material_count,texture_count,bake_count,row_count,message,error}`，state为disconnected/idle/analyzing/ready/syncing/failed。
- `blender_link.analyze` / `blender_link.sync`均按现有Host的单效果合同声明ExternalEffect（请求另一应用执行工作）。Sync后的正常网络Apply保留原场景写入/持久化边界。实际用户按钮点击只为该次调用赋可信policy，不增加确认checkbox/弹窗；不在本任务扩展Host/Registry组合权限模型。
- `blender_link.analysis` ReadOnly，args `{offset,limit,analysis_revision}`，返回`{analysis_revision,rows:[{id,parent_id,kind,name,details,bake_status,reason,path}],has_more,next_offset}`。id/parent_id为本snapshot内正整数，root parent0；kind为mesh/material/texture。页面默认256/最多1024，revision不符拒绝，防拼接旧结果。
- Editor窗口不持有Plugin指针。按status revision轮询，有新完整analysis才分页读取/重建TreeView；hidden不做昂贵查询。停止卸载后普通action_not_found转Unavailable，操作禁用。

## Implementation / Relevant Files
Python主线程controller+只读analysis，C++Server小型outgoing与Plugin控制模型，Editor core-owned BlenderLinkWindow及Window/Plugins菜单。Theme/styles/layout遵循UI architecture。

## Validation / Acceptance Criteria
- [x] 连接/重连/切scene不会自动FullSync或增量；显式Sync复用原生产路径。
- [x] Analyze真实mesh/material/texture/bake标记，调用期间Bake/FullSync/像素导出/资产写入次数0；失败/超限/旧request/断连状态正确。
- [x] 控制消息feature协商、owner threading、bounded queue/data和分块/epoch验证；Persistence/MeshCache既有smoke通过，生产导入路径在native07验证。
- [x] 原生Dock菜单/滚动/展开树、两个真实按钮，Light/Dark内容几何一致，无fake数据；插件卸载/重载窗口安全。
- [x] Debug build及有界隔离native Analyze→Sync实际End、Engine增量transform更新，用户配置恢复；不以构建替代运行时/UI验收。

## Known Follow-ups / Outcomes / Resume Protocol
可取消长bake、跨scene持久分析缓存、72白名单/AO优化另议。本次结果和命令写progress；恢复读README/progress/本文件，检查已有运行/ownership再继续。
