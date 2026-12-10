# M2 — Recipe 表示与持久化重构

> 前置：M1 PASSED。消除 `TerrainData::_recipe_json` 内嵌 base hex 与累计4096 dab 的结构性限制。保留 baked 资产、明确生成历史；不要在 M2 引入 GPU 预览。

## Purpose / Scope / Non-goals

将 baked data、Recipe、Undo 三种职责分开。运行时不再把 JSON 当作可变编辑数据；保存时才序列化；保留 v1 读取和算法版本1。暂不实现 Delta Undo（M3），不引入通用 AssetSystem schema 重构或外部数据库。

## Baseline / Relevant Files

`TerrainAuthoring.h` 的 `TerrainRecipe`（owned `_base`/flat `_operations`）；`TerrainAuthoring.cpp:1053,1248–1365` 的 `payload_hex` 和 bounded JSON；`TerrainAsset.h/.cpp` 的 `_recipe_json`/Validate/CPU payload；`TerrainAssetDocument.h`/generated 文件、`TerrainAssetHandler.cpp:30–,122–187,220–260` 的 native sidecar；`TerrainEditSession.cpp:213–355`；`TerrainAssetEditor.cpp:327–383,562–659`；`AutomationTerrainService.cpp:759–861` 与 `AutomationTerrainAnalysis.cpp:893–`。全仓检索 `recipe_json`，包括工具和 reflection。

## Implementation Design

### 1. In-memory ownership：不可变共享 base + 有序记录

采用最小可实现的 V2 结构，命名与现有代码统一，以下为约束性伪代码：

```cpp
struct TerrainRecipeBase
{
    TerrainData _data; // baked only; must not recursively own a recipe
    u64 _content_hash = 0u;
};
struct TerrainRecipeRecord
{
    Guid _id;
    bool _enabled = true;
    Vector<TerrainOperation> _operations; // ordinary op: 1; brush stroke: ordered dabs
};
struct TerrainRecipe
{
    u32 _version = 2u;
    u32 _algorithm_version = kTerrainAuthoringVersion;
    Ref<const TerrainRecipeBase> _base;
    Vector<Ref<const TerrainRecipeRecord>> _records;
    u64 _baked_content_hash = 0u;
};
```

将 Recipe ref 置于 `TerrainAsset` 的独立 authoring metadata（优先，不把可递归 recipe 混入 `TerrainData`）。如选择留在 TerrainData，必须保证 base 明确不包含该 ref 且 runtime hash/validation 不递归；不要同时维护 JSON 与 V2 两个权威源。`TerrainAsset::SetData` 封存 baked data 与独立 Recipe ref；已有调用处按需默认无 recipe。保留 `TerrainContentHash` 的 baked 语义，不因存储格式改变。使用现有 `Ref`、`Vector`，不要设计复杂 persistent tree：每笔只复制记录 ref 列表/新增一条 record，base 和过去 operation 对象共享；UI 只在选中时复制需要编辑的 record，reorder/disable 生成新不可变记录。不得在每笔重复 decode、base serialize/hash 或复制所有历史 operation payload。全量 digest 仅发布/保存/显式检查需要时生成或安全缓存。

记录是有序 recipe 语义；同一笔可包含多个 dab，不能任意合并/重新分布采样（Flatten/Smooth/Paint 顺序相关）。保留 op ID、algorithm version、enabled、seed、完整参数；record ID 与 op ID 各自唯一并明确作用域。旧 v1 flat list 迁移为每条单 op record，禁止猜测哪些属于同一历史笔划。UI History 以 record 为粒度展示、启用/禁用、移动；子 dab 可检查，但不额外实现复杂逐 dab 编辑器。普通单 op 仍可用既有参数编辑。

### 2. Native 持久化格式

沿用 baked `.alterrain` payload 与 `SerializeTerrainPayload`，不修改现有 payload v1/v2 语义。给 TerrainAssetDocument 新增 schema v3 的 recipe 描述（version、relative sidecar path、byte length、hash），移除新格式内嵌 `_recipe_json`。新增 versioned authoring sidecar，例如 `.alterrainrecipe`（文件后缀可遵循仓库命名规范），使用现有 `AssetSaveResult::_native_sidecars` 写入；不自行写临时文件或绕开 AssetStorage。采用简单定长 header（magic/version/header size、base metadata byte count、base binary payload byte count、records metadata byte count、hash）+ base metadata JSON（size/resolution/layers/import 等，复用原 WriteBase 除 hex 部分）+ 原 TerrainPayload binary + record JSON。所有长度以固定 little-endian 字段、checked add/multiply 解析，读取前校验文件大小和上限；禁止把本机 struct 内存直接 dump，禁止路径穿越。

base metadata 必须还原 `TerrainContentHash` 所依赖字段（含 layer/mask/坐标和 import，按实际 hash 函数核对），base payload 原封装 mask 数据，base hash 与 baked hash 校验。文件内容哈希与 baked hash 不同；sidecar 以内容 hash 命名，与现有 baked sidecar 相同的保存策略，保证文档引用在 sidecar 写入成功后才提交。先审计 AssetStorage 对多 native sidecar、删除/GC、失败回滚的支持，若目前只允许一个 sidecar，做最小扩展并保留原事务；不能让失败保存覆盖旧文件。V3 不能复用旧 schema==2 表示有 mask 的判断，显式按 payload 内容校验；旧 1/2 格式维持原校验。更新 reflection/generated 文件走仓库生成方式（不要漏生成字段）。验证缺失、损坏、错误 hash 的 sidecar 时 fail closed；不默默以 baked 为新 base。

保存时才 flatten records、编码 JSON；编辑每笔仅更新内存 ref。运行时 renderer/physics 仍消费 baked，不需要解析 Recipe；若现有 AssetHandler 必须加载 sidecar 才能保证数据完整，先统一加载，不额外造懒加载 subsystem；统计 recipe payload memory。保存/加载时所有上限明确区分：baked payload 现有128 MiB；base binary 复用相同上限；record metadata 初始32 MiB（不含 base；可依据实际 op 编码量调整并记录）；base metadata 有界；total file bounded。2049² 无 mask 的32 MiB raw base 不再被 hex metadata 限制。外部输入的大 stamp/profile 同样检查真实内存和编码上限，避免 DOS。不要直接扩大到无限制。

### 3. 迁移与 API

- v1 reader 严格沿用 bounded JSON decode，校验旧 recipe version、base hash、baked hash；载入后构建共享 V2 内存表示。旧资产无 recipe：首次明确编辑时从当前 baked 建初始 base；不是每次 Begin 都建。首次正常 Save 写 V3；旧 1/2 baked 内容仍等价。旧版本引擎读新格式不在要求内，README 提示。已存在的 v1 parser 只作为迁移/明确导出兼容接口，不再作为编辑热路径。
- `TerrainEditSession::Begin` 从 snapshot ref 初始化 recipe view，不 decode JSON；Working Data 复制 baked arrays 一次，不附带庞大 recipe string；保持 revision check。Apply/Replay 构建新记录或新 recipe ref，先计算候选结果，再原子更新会话。Commit 只为必要的 baked hash 边界扫描一次；M3 会消除命令重复 hash。`ResetBase` 必须保留原显式用户确认和 protected guard。
- `AutomationTerrainService` 现有 version=1、`base_hash`、`operations` flat 输入继续可用（视为 ordinary records，保留 per-request4096 cap）；V2 输出增加 recipe version、record count、dab count、estimated bytes、checkpoint availability。为回放现存 v2 分组数据提供 version2 records 入口或已有 replay 的明确适配；旧调用在不具备新格式语义时不伪装成 v1。`recipe_hash` 重新定义为版本化 canonical recipe digest（不再 hash 旧 JSON），输出算法/版本，旧外部依赖需迁移说明。`recipe_consistency` 校验 base/current digest 并可重放。自动化依然以 `base_hash`、expected revision 作为冲突前置条件。

### 4. 区分瞬时工作、累计记录与 Checkpoint

原 `_max_operations=4096` 是一个请求的防护阀，不再等于整个 asset 一生的 dab 数。每个普通 request/record 仍受 op count、footprint、working memory 控制。长期 recipe 以 record metadata 实际估算大小和明确 record 上限（初始建议 16,384 records；必须有总 bytes 限制）约束。对整份 V2 replay：一次候选复制、按顺序分组调用局部核，跨 record 验证唯一 ID 和前后保护语义；每个 record 受单请求预算，另设整次 replay 总工作上限（可由用户明确授权扩大，不能隐式无限）。不要把全量 replay 拆成多次公开 Publish；任何失败不替换当前资产。超出 replay 时间/工作预算返回可操作诊断，保留既有 baked 可编辑，不因历史 replay 超限而每次 Begin 强制 replay。

普通新 stroke 只 append record，预估新增记录内存/序列化上限，允许超过旧4096累计 dab。达到真正累计上限时：UI 提示当前 history 大小/上限与 `Checkpoint / Rebase`，显式确认后以现 baked 建新 immutable base、清当前可编辑 record log；可选先导出旧 recipe sidecar 到用户选定位置，或保留可撤销的旧 base/recipe（受 M3 历史预算约束）。拒绝/取消不改资产；AI 也必须提供显式 destructive/history-rebase 授权，不能借普通操作隐式 reset。默认不做自动 checkpoint；无限期保留可重放历史与固定内存预算本身不可兼得，必须显示真实策略。普通笔划到达旧4096不应再锁死，真正到达新的真实存储上限时给可恢复路径。不要把所有长历史无限塞在 Undo 中。

### 5. 内存统计与阶段依赖

`GetCpuPayloadUsage` 计 baked bytes 与 recipe base/records，注意共享对象被不同快照引用时不能作为每份物理独占；按照现有 memory owner 设施分离 used/reserved/shared 或明确保守统计。在 M1 的 snapshot history budget 中不要漏算 V2 ref 所保留的 base/records（可暂时保守计费），M3 用共享 retention 记账。M2 结束仍可能有 Undo 大对象限制，测试使用无 Undo 的 pure CPU codec/AI 测试入口或可容纳的1025场景；不能声称已经解决2049多笔的 Undo 问题。

## Validation / Acceptance Criteria (Gate M2)

- 旧 v1 有/无 mask recipe + 新 V3 有/无 mask，在相同算法版本下 save/load/replay baked hash 一致；单文件/sidecar 损坏、截断、路径非法、版本不支持、hash 不符及保存失败不会覆盖旧资产。
- 2049² 平坦地形的 V2 base 可编码、保存、加载和执行/replay 一条合法笔划；不受旧32 MiB hex 限制（Undo 超限属于 M3）。基线1025中，base 共享且连续 append 不反复序列化/复制 base。
- 在 pure CPU/可容纳编辑场景，累计 >4096 dabs 的多个合法 records 正常追加、重放；单个外部非法大请求仍被拒绝。Replay 中途失败不发布。
- 记录 reorder/disable、旧 v1 迁移、Checkpoint 确认/取消、AI base hash 冲突、保存再打开正确；验证 `recipe_consistency`。对外 API schema 和旧版本读取限制有文档。
- 编译、测试与 Trace 证明普通 Begin 不进行 v1 decode、普通 append 不做 hex/JSON full encode。M2 Gate 通过后更新 progress，进入 M3。
