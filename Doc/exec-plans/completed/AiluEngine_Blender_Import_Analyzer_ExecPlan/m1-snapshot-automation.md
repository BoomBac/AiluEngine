# M1 — Analysis Snapshot、聚合与 Automation

> 前置：M0 PASSED。先核对 M0 实际 reason schema、当前控制协议、现有 snapshot owner 和 capability。本文的新增接口名为建议契约，可在不改变语义时适配已存在接口，记录决策。

## Purpose / Scope / Non-goals

以一次现有 Analyze 为入口，建立可查询、可导出的结构化场景快照；覆盖实际 Full/Preview 导出集合，正确统计材质引用和 bake identity。完成 Blender producer → Plugin → Automation，保留旧 Scene tree。此阶段不升级复杂 UI、不改变导出行为、不新增 IPC。

## Architecture Constraints

Blender 是 route/identity/统计权威。插件只接收验证、拥有快照、建立查询索引和分页；Editor 不重复统计全场景。保持现有连接、权限、数据所有权、协议 v1/控制扩展兼容和生命周期。接收 staging 有界且不发布部分结果；断开/重载/新 Analyze 清理未完成数据。每次分页均固定 revision 与 snapshot owner。

## Baseline / Relevant Files

M0 的实际生产者、Plugin 控制和 Automation 注册、`Editor/Src/Widgets/BlenderLinkWindow.cpp`（`PollStatus`, `LoadPage`, `Submit`）。现有 `blender_link.status/analyze/analysis/sync`；status 的 `revision`/`analysis_revision` 不同，现有树页为 `offset/limit/analysis_revision`，`rows/next_offset/has_more`。先检查现有协议的 size cap、message ids、分页/完成机制，不能假定旧仓库中存在对应新文件。

## Implementation

### 1. 统一快照和覆盖范围

复用实际 Full Sync 的对象选择、evaluated slots、prototype/instance/merge eligibility；优先将生产枚举抽取为无副作用 helper 或共享现有 helper，不另写一个只遍历 `bpy.data.materials` 的“全场景”统计器。材质源 DataBlock 用快照内 ID、library/name 作展示；Object/Prototype/Slot/Texture 各独立 ID。保留 Scene tree 行和 ID；行可选关联 material_id、object_id、texture_id。ID 不跨 snapshot 保证稳定，不写 GUID。缓存 metadata / 材质诊断，每个源材质/有效变体仅解析必要次数；不可将每个 instance 展开成全部节点。

建议记录模型（按实际现有 serializer 适配）：

| Record | 关键字段 |
|---|---|
| SnapshotHeader | schema_version、analysis_revision、source/session/scene、coverage、available_modes、duration_ms、warnings、source generation/version（有则填） |
| MaterialRecord | id、name、library、export_mode、active_shader、channels/reasons、object_ref_count、slot_ref_count、mode-specific routes/identity_count |
| ObjectRecord | id、name、source/prototype/instance kind、mesh_id、source_uv、modifier/spatial、slots（稀疏） |
| BindingRecord | object/slot/material_id、mode、effective_route、object_reasons、identity_id 或 unknown |
| TextureRecord | image_id、path/library、resolution（可用才填）、role、planned_path、existence；不为分析解码图片 |
| BakeIdentityRecord | id、material_id、mode、resolution、dependency/identity reasons、ref count、关联 object IDs（分页）、estimated passes/pixels（可选） |
| Summary | unique source materials、objects/instances/prototypes、slot refs、bake-required source materials、indirect baked bindings、unique bake identities、unknown counts、route totals、reason histogram |

一份材质可能在不同物体上 Direct/Bake，材质 route 用 direct/bake/mixed/approximation/unknown/not_exported 等明确聚合值，不能丢失 Binding 层信息。Full/Preview 的实际策略以 M0 核对为准：返回 `available_modes`、各模式 summary/route；若本地 preview 与 full 的场景集合不同，要分别统计 coverage 和分母；旧 producer 仅能分析 full 时标记 preview unavailable，不伪造 0。显式 BAKE/DIRECT 与缓存命中按本地语义记录，区分 required/planned、estimated unique、actual executed（仅实际同步才有）。分析时不切换当前同步模式。

### 2. 统计口径

- `source_material_count`：实际导出集合中 unique source material；额外列出 unused（若已读取，不计入分母）。
- `object_ref_count`：不同实际导出 object/prototype/instance 引用（明确类型）；`slot_ref_count`：实际 sparse slot references。分别统计，禁止相混。
- `bake_binding_count`：effective route 为 bake 的绑定；`unique_bake_identity_count`：按生产实际 dedup/identity 等价划分；对象重复引用不是新增 bake。若 identity key/instance coverage 不完整，提供 known count + unknown scope，不给精确总数。
- `identity_amplification_ratio` = unique bake identities / distinct source materials with effective bake bindings（分母为 0 则 null）；注明这是预测规模，不是运行耗时。
- Reason Histogram 统计 unique materials、unique affected bindings、unique affected bake identities（按 mode/code 对集合去重）。单个 identity 可有多个 reason，明确不可直接相加。identity 原因/approximation/actual decision/potential blocker 分组统计。原始 Node Histogram 不作为触发次数。
- Preview 中即使某 reason 已被允许，也保留其 approximation 证据，不能将其计入 preview 的 required bake；Full 的 reason ranking 可供对照。
- 分辨率使用有效 override/default；pass/pixels 仅在生产可预测时记录，明确估算公式、常量通道省略与缓存不确定性，不推断秒数。

### 3. 协议与有界快照发布

优先扩展已有 Analyze 回复/分片机制、协议 capability；采用 additive 字段或现有 versioned control message。不能将全量 JSON 塞入 status 或单个超大 packet。先检查当前 server/parser 及 transport max size，必要时按实际 message budget 分批；约束记录 count、字段长、node path depth、累积字节和引用数量。建议初始上限：树 200000 行（保留）、查询每页 256，详细记录/快照及单页字节预算依据现有 transport cap/实际 fixture 决定并在 progress 写出具体值。超过上限显式 `analysis_too_large` 或 `coverage_partial`（注明遗漏），不静默截断或部分发布成功。可取消时沿用现有控制能力，不新增假取消。

插件持有 staging snapshot（校验 revision、owner/session、序号/重复、referential integrity、record types、有效 route、bounded strings/arrays）；仅在合法完成标记且全部校验后发布不可变 current snapshot。与旧树同一 revision；旧 plugin/add-on 协商不支持时退回现有树。接收中出错、disconnect/reload/source change 时 fail closed，不将旧结果当最新。避免在 network worker 直接修改 Editor UI 或 owner state；遵循现有控制路径。

### 4. Automation 查询契约

保留 `blender_link.status/analyze/analysis/sync` 的已有行为和字段。新增 capability（例如 `detailed_analysis_supported`）及 schema version；status 只增加常量大小摘要和 state。所有新增只读方法按当前 Registry schema、ReadOnly 权限注册，参数边界、错误码和描述明确。可按已有接口扩展而非重复注册，但必须保持以下可查询性：

| API | 请求 | 返回 |
|---|---|---|
| `blender_link.analysis_summary` | analysis_revision，mode | header/coverage、counts、reason groups、有限 Top K、数据可用状态 |
| `blender_link.query_materials` | analysis_revision, mode, search?, route?, reason?, sort_by?, descending?, offset, limit | stable ordered material summaries, total_count, next_offset, has_more, revision |
| `blender_link.inspect_material` | analysis_revision, material_id, mode | material details、channel evidence、identity/ref summary，bounded detail（若过长提供分页） |
| `blender_link.query_material_references` | analysis_revision, material_id, mode, offset, limit，identity_id? | bindings/object/identity pages，含现有 Scene row_id（若可用） |

所有请求必须校验 mode、ID、revision、enum、offset/limit；limit 1–256，稳定 sort + id tie-break，search/name/library/reason code 字段定义清晰；unknown filter 明确报错。分页必须是固定 snapshot 上的查询，过滤/排序变化后 reset offset。禁止每页重新扫描 Blender，使用现有 C++ snapshot 及轻量索引（可为每个 snapshot 延迟构建一次 sorted vector）。详情不默认返回全部引用，摘要 Top K 有界并返回总数/是否还有。缺 capability/无 snapshot/stale revision/unknown ID 各有明确错误，不能返回空列表冒充成功。保持 RPC owner thread、permission 校验；测试不依赖外部 UI。

示例请求（提议）：

```json
{"analysis_revision":12,"mode":"full","route":"bake","reason":"NORMAL_STRENGTH","sort_by":"bake_identity_count","descending":true,"offset":0,"limit":20}
```

### 5. 报告/Agent 入口

复用现有 Analyze producer 创建报告，而非独立分析路径。提供本地 headless runner（已有则扩展）或基于现有 Automation API 的报告脚本，可在无 Engine 时 native Blender 读取同一 snapshot。输出 `material_bake_analysis.json`（含 schema、mode、coverage 和全量结构）、`material_bake_analysis.md`（summary、ranking、identity amplification、detail）。保存到显式测试 output 目录或现有诊断目录，禁止修改 source blend；报告导出路径由用户/测试 runner 提供、受当前权限约束。避免将绝对文件路径暴露到不必要的 UI 状态；本地报告允许实际源路径。缺少图像不阻塞图分析，标 missing/unverified。CLI 调用形式以实际脚本为准，记录在 README 或插件使用文档。

## Validation / Acceptance Criteria

- M0 fixture + 真正导出枚举对比：普通/linked library/collection instance/GN prototype、稀疏 slot、object override、共享 mesh、不同 scale/spatial/modifier、full/preview/explicit override；验证 source/binding/identity/route 与实际生产计划一致。可用 recorder 对照生成的 material GUID 去重，不为 Analyzer 执行大规模 bake；无法覆盖项必须明确标 unknown。
- 验证 multi-reason 去重、material mixed、zero denominator、unused、unknown、同名 linked 材质、稳定排序、repeated analyze 稳定统计。JSON/MD 来自同一 snapshot，报告真实而非示意。
- 分页 0/1/256/257、过滤、排序 tie、缺字段/重复 ID/错误 parent、恶意过长或超限、revision mismatch、disconnect/reload、新 Analyze、旧 capability、partial failure；不发布坏快照，不泄漏内存。
- 普通同步与控制协议回归通过；旧 Editor/Addon 兼容策略按本地能力验证。使用现有 native/transport smoke，必要时在 gate 一次构建；记录证据与命令。
- Gate：能够通过现有 Automation 触发分析并查询正确 summary、materials/detail/references；现有 Scene tree 仍可查询；无副作用、未覆盖范围清晰。未过不得进入 M2。

## Known Follow-ups / Outcomes / Resume Protocol

M2 接 UI，M3 才做机会统计与时间关联。本阶段禁止引入新转换规则。更新 progress，记录真实 schema、协议 capability、限制、输出路径与 Next Step。
