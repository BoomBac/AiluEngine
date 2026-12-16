# M0 — 共享路由与结构化 Bake Reason

> 前置：README、progress 已读；本地 Analyze producer 与 Full/Preview policy 已定位。仅此阶段修改生产判定的诊断接缝，不改变任何实际导出决策。

## Purpose / Scope / Non-goals

让现有 Analyze 不再只有字符串 reason，而能解释材质自身每个通道的判定、显式 override、Object 关联触发与 Bake Identity 的区分原因。只读分析，不运行 bake，不改变材质导出策略，不做 UI/API 大改。

## Baseline / Relevant Files

以本地 `material_sync.py`、`material_bake.py`、现有 Analyze 模块、`identity.py`、`object_sync.py`、`mesh_sync.py`、`dirty_tracker.py` 和原生测试为准。先记录实际 Full/Preview 路由选择点、显式 DIRECT/BAKE 优先级、缓存命中处理、实例/atlas 规则。历史代码 `_can_export_direct` 检查 Surface、primary shader、常量、图片、approximation；`requires_bake_for_object` 对无源 UV 或显式 atlas 的其他材质有二次判断；`_bake_identity` 可受 modifier、空间坐标、mesh/slots/scale 影响。若本地已演进，更新定位和 fixture 预期，不回退实现。

## Architecture Constraints

- 权威判定与生产保持一致，允许诊断额外遍历但不得改变生产的短路、visited 集合语义或返回值。
- 所有 bpy 在主线程；禁止 `get_guid` 写属性、`prepared_mesh`、`bpy.ops.object.bake`、`smart_project`、`_image_path`/PNG、network send。仅需几何信息时复用 `EvaluatedMeshInfo()`，`to_mesh_clear` 必须对应拥有者执行。分析缓存不得进入生产 `_payloads` 等缓存。
- 不遍历所有节点就断言是 bake 原因：按生产实际有效路径。独立标记生产保守全树扫描（若存在）与可达节点证据。

## Implementation

### 1. 建立判定基准

先在小 fixture 对现有各模式、override、对象/实例获取 route，必要时记录材质包/UV 验证。基准使用当前生产函数；不为测试运行全场景。不要把 `requires_bake=true` 等同于实际发生 bake：后续还可能因没有有效 surface/faces、缓存命中或未被导出而不执行。将 policy、planned route、eligibility/execution 分开。

### 2. 可选诊断收集器

优先为现有 `_can_export_direct(material, diagnostics=None)`、`_image_source`、`_constant_input` 等增加可选 recorder；若本地已有 reason API，扩展而非复制。新增数据类型可以使用轻量 dataclass 或普通 dict，不新建框架。

建议输出：

```json
{
  "route": "bake",
  "export_mode": "AUTO",
  "active_surface_shader": "BSDF_PRINCIPLED",
  "first_failure": {"code":"UNSUPPORTED_NODE","channel":"roughness","node_type":"MATH","operation":"MULTIPLY","node_path":["Surface","Roughness","Multiply"]},
  "channels": [{"channel":"base_color","status":"direct_texture","image_id":17,"reasons":[]},
               {"channel":"roughness","status":"bake_trigger","reasons":[{"code":"MATH_OPERATION","evidence":"texture multiplied by scalar","role":"decisive"}]}]
}
```

此为结构示意，字段在 M1 定协议。`route` 描述材质/物体最终计划，通道 status 描述判断结果（constant/direct_texture/bake_trigger/approximation/not_checked/unknown/not_applicable），不是独立 bake pass。逐个记录实际 source shader、socket 名、link、image 引用、已解析 constant（可选）、group instance 路径、节点名/type/operation、reason code 和 evidence。路径使用有界数组，区分同名 group 实例，不能使用裸 Python pointer 作为持久化标识。

在实际分支条件上记录 first decision（例如提前 false；若最终 `not approximations` 才失败则记录该集合中首个实际证据并标明 final aggregate）。当诊断收集全部通道时保留第一次权威判断，并对之后扫描所得标注 `additional`；不把未访问的潜在阻塞冒充 first failure。对递归循环/深度上限/无有效 Surface/unsupported closure，输出原因与 unknown。对未检查的 BSDF 输入明确 not_checked，不把 Direct 当成视觉完全等价。

### 3. 原因分类与证据

最少覆盖下表，实际本地规则没有该原因时不凭空生成：

| Reason code | 记录条件 / 证据 |
|---|---|
| EXPLICIT_BAKE / EXPLICIT_DIRECT | 用户 override；DIRECT 是 suppression，不是 bake trigger |
| UNSUPPORTED_SURFACE_SHADER / LAYERED_SHADER | 实际 active closure、Mix/Add 与透明例外 |
| CONSTANT_EVALUATION_FAILED / UNSUPPORTED_NODE / IMAGE_SOURCE_NOT_FOUND | 当前通道为什么不能表示；具体 node path，不只输出通用失败 |
| EXPLICIT_UV_CONNECTION / TEXTURE_MAPPING / NON_FLAT_PROJECTION | Vector 已连接、实际坐标来源、Mapping 类型/常量参数；区分具体规则及附加证据 |
| COLOR_ADJUSTMENT / MATH_OPERATION / MIX_OPERATION / PROCEDURAL_TEXTURE | active input、运算名、常量输入/纹理依赖，未解析分支标 unknown |
| NORMAL_STRENGTH / NORMAL_UV_MAP / NORMAL_SPACE / BUMP_NODE | 实际条件、强度/space/UV、是否已有特殊 runtime bump 支持 |
| LINKED_EMISSION_STRENGTH / UNSUPPORTED_OPACITY | 实际失败的输入及透明确切分支 |
| MISSING_SOURCE_UV / FORCED_ATLAS_BY_OTHER_MATERIAL | Object 二次判断，仅当规则实际触发；关联触发材质/slot |
| MODIFIER_IDENTITY / SPATIAL_IDENTITY / MESH_SLOT_SCALE_IDENTITY | identity 选择原因，不混入 bake trigger |

稳定 code 与人类文本分离；未知 code 向前兼容保留原样。一个节点可能有多个证据，按 code/channel/path 去重。明确 approximation 已被允许（preview/direct）与强制 native bake 的区别。保留现有对 unsupported shader 的实际 skip/fallback；不能把输出缺失标为 direct success。

### 4. Object 级和 identity dry-run 接缝

将原有 `requires_bake_for_object` 的二次条件以同一权威 helper 解释；保留 sparse material slots/OBJECT override/converted mesh 的实际材质表；记录触发 slot、Source UV、显式 atlas、modifier/spatial。将 `_bake_identity` 中的选择语义与 GUID 写入分离：复用决定 identity 的纯规则，诊断使用只读现有 source id 或分析内 session ID，保留共享 equivalence；未能匹配生产 GUID collision/repair 时标估计或 unknown。禁止调用任何可能为 datablock 创建 GUID 的函数。实际数量聚合留 M1。

### 5. 最小集成

在本地已有 Analyze 生产者接入 collector，至少支持开发态 JSON 诊断或测试直接访问。旧树行 `reason` 继续兼容，不强制改协议。正常同步未启用 diagnostics 时不分配详细 reason/path、不过度遍历。复用现有 source depsgraph 获取/metadata cache；不要提前做 M1 全快照优化。

## Validation / Acceptance Criteria

- Native Blender fixture：无节点/简单常量、直接图片、无有效 Surface/volume-only、显式 UV、identity 与非 identity Mapping、Math 常量、Image×Constant、Gamma/ColorRamp、Mix fac=0/1、Normal Strength、Bump/Noise、Nested Group 与透明 Mix、DIRECT/BAKE、混合材质槽无 UV/显式 atlas、共享 mesh/不同 scale/modifier/spatial；对本地 Full/Preview 两模式检查实际 precedence。
- 原有 route fixture 逐个比较分析前后权威布尔/route，检查首个失败与 additional；存在无关死节点时不误报实际触发，历史保守扫描规则如影响结果应明确归因。对全部原因缺失的 bake 不允许静默通过（可 unknown + 证据）。
- Guard 确认 analyzer 不调用 Bake/atlas/图像转换/发送/写 GUID；源 blend、相关 data/custom properties、选择/active/mode、datablock counts 无变化。异常与 recursion 上限可返回显式失败或 unknown，清理临时 mesh。
- 普通 export 回归验证 payload/route/必要 UV/绑定无变化。仅 Python 改动不需要重新编译 Engine；用现有 Blender smoke。记录命令与证据、未覆盖项。
- Gate：fixture 与生产判定一致，诊断只读且结构化；未完成标 BLOCKED/FAIL，不进入 M1。

## Known Follow-ups / Outcomes / Resume Protocol

下一阶段做全场景快照和 API。本阶段不做算法优化。完成后更新 progress：实际文件、route 基准、失败/补充原因规则、测试路径、限制和 Next Step；恢复时只读本阶段及 README/progress。
