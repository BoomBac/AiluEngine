# M1 — 消除材质分析、临时资源与绑定冗余

## Purpose / Scope
保持当前 2048px 烘焙质量与材质路由，减少确定存在的重复 CPU 操作、临时图片/转换和 Engine 材质引用者扫描。2026-12-12用户明确放行M0并授权本阶段实现；M0原始FAIL/中止和未建立的完整场景/GPU验收不改写为PASS。只使用同一输入和现有质量契约对比。

## Non-goals / Architecture Constraints
不修改 bake identity 语义（仅缓存现有结果）、图节点支持、UV/几何布局、色彩/alpha/normal/scalar 语义、协议及资产持久化；不增加跨会话长期缓存。本阶段的缓存是短期、可丢弃的，Blender API 仍为主线程。

## Baseline / Relevant Files
`Tools/Blender/ailu_live_link/{material_bake,material_sync,object_sync,mesh_sync,dirty_tracker,identity}.py`、`Plugins/BlenderLiveLink/{Inc,Src}/LiveLinkSession.*`。重点定位 `_session_evaluated_info`、`ExportSession`、`requires_bake`、`requires_bake_for_object`、`_bake_identity`、`prepare_object_materials`、`_export_materials`、`_export_scalar_texture`；Engine 的 `_entity_material_guids`、UpsertObject/InstanceBatch/Material/Delete/End/Reset。先读 M0 的 phase/counter 和对应原生 smoke。

## Target Outcome
相同输入/画质下，重复 Node Graph traversal、集合复制、非目标 bake image 数、等价 scalar PNG 转换以及材质引用者查找次数下降；wire 语义、geometry、material bindings 和渲染输出不退化。

## Implementation / Milestones

### M1.1 — ExportSession 内材质分析缓存

- 扩展现有 ExportSession 生命周期，不新建全局 manager。建议 MaterialAnalysis 缓存源材质 ID/pointer 在当前 session 的 `requires_bake`、spatial coordinate dependency、直接路由判定及确定可缓存的只读通道分析；ObjectExportInfo 缓存 evaluated material sparse slots（含 OBJECT overrides）、source UV、object_needs_bake、bake identity、每个 slot 的最终 GUID/是否需要烘焙。
- 缓存 key 只在当前源 snapshot 内有效；不缓存临时生成材质/被释放的 evaluated mesh、RNA socket 等不稳定引用。对象状态随源 depsgraph/geometry/material 改变时 invalidate；外层退出/异常清空；incremental 不在 session 内时保留原逻辑或使用明确短期 scope。缓存不改变 `_uses_spatial_coordinates` 当前保守语义。
- 先保证缓存函数纯读源对象；处理 GUID lazy writes 与 ExportSession entry 顺序，避免 GUID 修复前缓存错误 ID。递归调用先计算 MaterialAnalysis，再 ObjectExportInfo，再 slot routing/GUID；避免递归回到未完成对象缓存。不要让 `object_needs_bake` 使用尚未计算的最终 slot route 形成循环。
- 用当前 `_session_evaluated_info` 统一获取 evaluated 材质槽与 source UV，传递已验证的 depsgraph；不盲目复用在 context/window 切换之后可能失效的 graph 或 mesh。M0 若显示重复 to_mesh/atlas evaluation 显著，可消除同一有效 snapshot 的重复读取，但保持当前安全 to_mesh_clear/mesh release；不做无界 mesh cache。
- `seen = set(sent_materials) | _payloads.keys()` 改为分别查询 `sent_materials`、`_payloads` 和局部 `scheduled_guids`，防止每物体复制所有历史结果；保留同一 material GUID 仅生成一次和 packet 发布顺序。
- 统计 analysis calls/cache hits/misses、源材料数、重复 evaluated conversion、scheduled duplicate skips。测试 shared material、nested group、同 material 多 slot、linked data/OBJECT override、空间/UV 材质、modifier 与 no-UV、explicit BAKE/DIRECT、GUID repair、incremental 后重新求值。

### M1.2 — 非目标槽共用 Dummy Bake Target

现状：2048² float RGBA 约 64 MiB/target；`_export_materials` 每 channel 为每非目标 slot 复制材质、创建同分辨率 `AiluOtherTarget`，这些图片仅用于隔离非目标 faces。目标 batch 内各真正输出的 material target 必须独立。

- 每 channel 创建最多一个共享 dummy material/image（仅当存在非目标 slots）；保持当前同分辨率、float_buffer、色彩空间、active image node、材质槽 index 和 polygons material_index，确保非目标写入绝不覆盖任一有效 target。不要用有效 target、改 UV 或删除 faces 来节省时间；先不减小 dummy 分辨率。若 Blender 原生 bake 对共享 dummy 存在 UV overlap/clear/normal 行为差异，不启用该路径并记录证据，不能牺牲正确性。
- cleanup 集合只注册一次 dummy，pass 完成或异常 finally 删除一次；覆盖 normal skip、scalar constant skip、emission skip、null slots、同 GUID 多槽、多个分辨率 batch。现有 4-entry atlas LRU 和 128 MiB batch 策略不调整。
- 对照原生 CPU Bake：多材质 8+ slots（一个和多个目标）、overlap UV、alpha coverage、normal、各通道输出，比较真实输出 target bytes/解码值（明确既有浮点噪声阈值）。检查目标/非目标 image 不别名、原始材质槽/scene/view layer/datablock 数恢复、故障注入无泄漏。指标 dummy_targets_created、target_pixels、peak memory，真实目标 pixels 与 passes 不变。

### M1.3 — 共享 Scalar Texture 转换结果

- `_export_scalar_texture` 当前 key 包含 material、input_name、image、尺寸、channel。输出像素实际由 image snapshot、channel（含 luminance vs alpha vs R/G/B）、colorspace/linear encoding、尺寸、conversion version 等决定。使用转换语义身份，而非使用者 Material 或 input_name；只有已经确认数学等价的转换共享。
- 以 session 内 source pointer + content generation 或现有 invalidation revision 为最低身份；不可仅以原始文件名判断。输出临时文件名由完整 key 的稳定 hash/版本决定，避免不同转换互相覆盖、材质名称引起路径变化；文件 ready 后缓存；如果跨 session 现有缓存保留，则源图变更、重载、packed/generated edit、colorspace/size 改变、删除/失败时正确失效，M1 不新增持久索引。
- Engine 能识别同一输出路径但仍按完整导入语义区分不同 content/normal/sRGB/sampler。不要错误地让同一 PNG 在不同颜色空间复用 runtime Texture；不要扩大 `_packed_image_cache` 到大量长期 float arrays。
- 验证两个材质同 channel 只转换一次、不同 channel/linear setting 独立、改图后正确重生成、透明/roughness/metallic values 不变。记录 conversion_count、hit/miss、PNG bytes、Engine texture load misses。

### M1.4 — Material 反向引用索引

当前 `UpsertMaterial` 遍历 `_entity_material_guids` 全表；维护 `material_guid -> object_guid set` 的 session 内辅助索引。建议集中 helper `UpdateObjectMaterialGuids(object_guid, new_guids)` / `RemoveObjectMaterialGuids`，作为 `_entity_material_guids` 唯一变更入口。

- 对 old/new 去重后的非空有效 GUID 差集更新索引；保留原稀疏有序 slot vector；重复槽只建立一条反向关系。空用户集合清除。UpsertObject、UpsertInstanceBatch（含静态批/原型派生实体）、对象 delete/type change、End prune、scene reset/Clear、失败恢复全部审计。资源/对象 GUID 与资产 GUID 不混用。
- UpsertMaterial 只遍历用户集合，仍检查 entity alive、mesh/slot mapping、组件有效；尚未有 mesh 的 object 仅更新 material map，PublishMesh 负责最终绑定。保持 fallback/checker、slot order、`_p_mats`/`_material_guids` 及编辑/资产发布契约；不以优化为由改 runtime material ownership。
- Debug/测试提供从 `_entity_material_guids` 重建 oracle，比较反向索引（不在每个 release update 全量校验）。测试同材质多 slot、换材质、无 mesh、删除、type change、实例、reconnect/full reset、End prune。记录全扫描移除与实际用户 visit 次数。

## Validation / Acceptance Criteria
- [x] 每个子项先过相应 Python/native or C++ fixture，保留失败证据；M1 最后一次整合 Debug 构建（若修改 C++）。
- [x] 原生 direct/BAKE、constant channel、scalar、normal、evaluated slots、instance、dirty tracker smoke；材料/geometry/UV oracle、PNG 目标和小场景 GBuffer/final 与 baseline 等价。固定1408×768/AA0、原生三帧A/A及A/B差异均0；详见progress。
- [x] 目标重复分析1217→11、dummy10→1、同scalar consumer转换2→1、用户访问4100→4；源slot/UV与故障cleanup通过，保留dummy原策略。计数不等于整景吞吐或内存峰值收益；采样内存没有确认改善。
- [ ] 至少一次真实 The Shed native 对照（相同质量、插件版本记录、M0 schema），报告分析/target/转换/绑定计数、wall 与 memory；确认不退化。量化加速需要重复试验。
- [x] progress与性能工程笔记更新证据、失败、限制与下一步；停留M1，不进入M2。

2026-12-12实际状态：四项IMPLEMENTED，有界验收PASS；完整场景验收OPEN，不将本milestone标为完整PASS。真实The Shed原生source A/B和双对象原World/Camera Engine A/B均已完成（35独立checks、M0 schema、wall/memory/持久化数据见progress），原始完整场景及原失败大前缀仍未完成。没有恢复用户已中止的71.9min生产。两对象单槽样本dummy=0，不外推全场景dummy收益；FinalBlit在旧臂A/A=2/255噪声界内通过，非字节一致。稳定吞吐、整景内存和最终全景视觉认证仍未建立。

## Known Follow-ups / Outcomes / Resume Protocol
更精细的 bake dependency identity、跨进程 bake artifact、并行编码均不在本阶段。写入 progress；恢复时只执行尚未完成的子 gate。
