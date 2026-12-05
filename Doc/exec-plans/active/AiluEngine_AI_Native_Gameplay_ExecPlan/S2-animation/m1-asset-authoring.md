# S2-M1 · 动画资产声明式创作与绑定

## Purpose / Scope

将 Agent 的结构化描述转换为现有真实动画资产。完成 Sprite Clip、Controller、BlendSpace 创建/校验/修改，支持查询现有骨骼 Clip、绑定 AnimatorComponent。输出必须可由现有 Editor 打开、修改、保存并被 Player 消费。

## Relevant Files

`Animation/{Clip,AnimationControllerAsset,AnimationController,AnimationInstance,BlendSpace,AnimationEvent,SpriteAnimationBinding,SkeletonAnimationBinding}.*`（以实际文件路径为准），动画 AssetHandler/Artifact，`Editor/**/Editors/Animation*`，`ScriptAnimator.*`，`Component.h`、`EntitySerializer.cpp`、`PrefabSystem.cpp`、`BuildAssetGraph`、AutomationContentService/ReadModel（后几项为共享请求）。

## Implementation

### 1. 审计与资产种类

先列真实 Clip 存储（2D/3D）、时间单位、FPS/轨道/帧/事件、RootMotion、引用 GUID、BlendSpace 支持维数与 sample 类型、默认值与索引限制，复用已有 `AddParameter/AddState/AddTransition`、Clip/BlendSpace 创建和序列化 API。确认现有 importer/Artifact，禁止直接写二进制数据或生成另一种 `.alasset` 格式。

- `asset.create kind=animation_clip`：本阶段必须支持 Sprite 帧序列（已有 Sprite GUID/URI、持续时间或 FPS，明确一种主要输入）、loop/事件（loop 若属 state 则放 state，不复制属性）。对 3D Clip 先支持 inspect/query 已有导入资产、类型与时长校验及绑定；导入/裁剪在 M3。
- `asset.create kind=animation_controller`：parameters、entry、states、transitions、Any State、motion refs、loop、speed、duration、exit time/conditions，支持现有真实 motion 类型，不添加运行时语义。
- `asset.create kind=blend_space`：轴/维度/范围（只支持现有 runtime 维度）、sample positions 与 clip refs，检查重复/退化点、参数类型及 motion duration，使用现有插值规则。
- 增加 `AnimatorComponent` 的安全读写与 asset binding；确认 runtime 立即刷新或 reload 生效的边界，不能只写 GUID 不设置必要引用。与 `scene.set_property`/`asset_refs` 兼容，Prefab/Clone/Save/Load/Build closure 验证。

### 2. Controller 输入契约

用名称或显式 authoring ID 表达引用，内部一次解析为实际 u16。名称唯一，禁止未知 state/parameter、索引溢出、错误类型、空 motion、非法 speed/duration、NaN/Inf；同一名称变更通过显式 rename 而非 delete/add。保留现有 Any State 与普通 transition 优先级，顺序必须确定；不能引入表达式 parser，条件使用 `{parameter,op,value}`；trigger 条件按真实 `kTriggered` 语义。示例（S0 锁定具体字段）：

```json
{
  "kind": "animation_controller",
  "path": "project://Animations/Player.alasset",
  "parameters": [{"name":"Speed","type":"float"},{"name":"Attack","type":"trigger"}],
  "entry": "Idle",
  "states": [
    {"name":"Idle","motion":{"kind":"clip","asset":"<idle-guid>"},"loop":true},
    {"name":"Run","motion":{"kind":"clip","asset":"<run-guid>"},"loop":true},
    {"name":"Attack","motion":{"kind":"clip","asset":"<attack-guid>"},"loop":false}
  ],
  "transitions": [
    {"from":"Idle","to":"Run","conditions":[{"parameter":"Speed","op":"greater","value":0.1}],"duration":0.15},
    {"from":"Run","to":"Idle","conditions":[{"parameter":"Speed","op":"less_equal","value":0.1}],"duration":0.15},
    {"from":"any","to":"Attack","conditions":[{"parameter":"Attack","op":"triggered"}],"duration":0.1},
    {"from":"Attack","to":"Idle","has_exit_time":true,"exit_time":1.0,"duration":0.1}
  ]
}
```

字段含义与真实 `AnimationController::CheckTransition` 等代码核对；exit_time 是 normalized time 还是其它单位必须明确。入口构建完整候选资产→验证→保存，不先提交空 Controller。Any State self-transition 或同时满足条件按实际行为诊断，不能静默改求值优先级。

### 3. Validation / Patch

提供 `animation.validate` 或等价 asset validation，返回 diagnostic code/path/reference：missing_motion、invalid_parameter_type、invalid_entry、bad_index、duplicate_name、structurally_unreachable_state、ambiguous_transition（可保守警告）、invalid_event_time、incompatible skeleton/track（真实绑定规则支持时）。不可达只做结构可达分析，不宣称能推断任意运行条件；冲突只在可证明时 error，否则 warning。

局部修改 Controller/Clip/BlendSpace：复用现有 asset revision 与 working copy/Undo；操作按名称/ID（例如 rename_state, add_transition, update_condition, replace_motion）；删除有引用对象默认拒绝，显式修订后统一重新映射 index，保留其它节点顺序、GUID 与引用。避免直接替换全资产而让打开的 Editor dirty 内容丢失；没有稳定 state GUID 时不为本轮强制改变持久格式，使用 revision + unique name/explicit op。

## Validation / Acceptance Criteria

- [x] 通过公开 Automation 创建 3 帧 Sprite Clip、Idle/Run/Attack Controller、至少一份实际支持维度 BlendSpace；绑定真实 Animator，资产可在现有 editor 中打开和保存；保存后新进程加载得到一致结构/引用。
- [x] 真实 controller 求值/序列化测试验证入口、转换条件、exit time、Any State 优先级、事件边界、sample refs；BlendSpace 样本合法/退化 case 按现有规则处理。
- [x] 无效引用/名称/类型/非法浮点/索引上限/循环或错误事件时间被拒绝；创建失败无资产残留；patch 只改变目标内容，删除/重命名正确重映射索引；dirty/revision conflict 与回滚验证。
- [x] 依赖闭包包含 Clip→Sprite/Texture、Controller→Clip/BlendSpace、Skeleton 相关真实依赖；未把 editor preview mesh 错当 runtime required。现有资产兼容，保留 GUID。
- [x] 运行实际动画、asset、serialization、Script regression 相关目标与 Automation smoke，build-debug PASS；记录胶水接入和实际 Editor 证据，视觉预览深度验收到 M3。

## Outcomes / Resume Protocol

交付真实资产 handler/adapter、校验/Patch、Animator descriptors 与 fixtures；更新 S2 progress，独立 commit，M1 PASS 后进入 M2。


## M1 acceptance evidence / final gate

M1 PASS (approved_shared_commit), Integration final approval451f71cac70dc333fea37680b7b681042bc71ed1; accepted compiled source03f6c2d6.
Acceptance rows above are supported by the source-context evidence in progress.md:
1. Public authoring315/cold54 plus actual three-editor183/exit0 and real Scene/Clone/Prefab binding.
2. Native170, actual ordered Controller/event preservation, focused Blend55/cold28 and animation baseline16.
3. Domain invalid/dirty/revision cases plus IR009 shared native83 and own public Recipe97 with complete failure state comparisons.
4. Actual Graph/asset closure, preview classification and real FBX-derived Skeleton preservation cases.
5. Recorded defaultDebug, affected target batches, ScriptSmoke/ScriptRegression13 and final IR009 wrapper Engine/Editor Debug increment.
These suites were not all rerun on the final DLL. Preserve their recorded source hashes and limits; see progress.md and original receipts.
Historical Recipe01/02 FAIL and their unexecuted comparisons remain historical. New Recipe IR009 is a fresh run, not a reclassification.
No visual/native-input/parallel-render/Cook/Player/S4 acceptance; M2/M3 remain NOT_STARTED in this follow-up.
