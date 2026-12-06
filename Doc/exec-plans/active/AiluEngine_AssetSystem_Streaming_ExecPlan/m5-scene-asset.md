# M5 — Scene Asset / Runtime Scene Separation

> 前置：M4 PASS。只分离场景描述与实例，默认仍全量加载；不做 streaming 距离策略或 scheduler。

## Purpose / Scope / Non-goals

`SceneAssetDocument` 是可读、可共享的资产描述；`Scene` 是独立 ECS 运行时实例，由 SceneMgr 所有。统一 Scene/Prefab/后续 streaming 的组件恢复路径。保持现有 scene format/Prefab/Play/Save/HUD/物理等行为。

## Baseline / Relevant Files

SceneAssetHandler::Load/Save、AssetDocument.h、EntitySerializer.h/.cpp（BuildEntityDocument）、Scene.h/.cpp、PrefabSystem、ScenePhysics3D、EntityReference、SceneLifetimeReference、SceneMgr、GameUIService、PlayerApp、AutomationSceneService、BuildAssetGraph、RenderPipeline::ReleaseRetiredRuntimeScene 调用点。

## Design / Implementation

### 1. 资产类型与加载职责

现有持久 `.almap` header 的 GUID、URI 和 type string 保持；runtime type mapping 在 handler/type resolver 明确将原 `Scene` 资产类型映射到 `SceneAssetDocument`，不得生成新 GUID 或把旧 `.almap` 转换成第二份文件。`Load<SceneAssetDocument>` 只反序列化/校验 document，不初始化 ECS、图形资源、脚本、物理，不 Acquire 所有实体依赖；CPU-only 支持。Scene 对应 handler 的 Load/Save 转为 document IO，Save 不从 Registry 找 active runtime Scene。

`SceneMgr::OpenScene` 解析资产 GUID，Acquire/Load document，创建运行时实例；SceneMgr 保存必要 document pin/immutable snapshot，Editor/Play/temporary/runtime scene 都有明确 owner 和 retirement。注册的 Scene document 不等于某个 Scene 实例；删除/替换实例不注销资产。两个实例的 ECS、Physics world、script state、edit revision、GPU caches 独立。现有 Player startup 和 Editor 全量 load 通过新 API，不能保留 `Load<Scene>` 返回缓存 Scene 作为兼容旁路。

### 2. 通用恢复路径（不要复制组件 switch）

```cpp
struct EntityLoadContext
{
    const ResolvedAssetSet *_assets = nullptr; // 借用已就绪、持 pin 的依赖集合；由调用者保证 lifetime
    bool _preserve_guid = true;
};

class EntitySerializer
{
public:
    static SceneEntityDocument BuildEntityDocument(const Scene &scene, ECS::Entity entity, u32 sibling_index = 0u);
    static bool InstantiateEntities(Scene &scene, std::span<const SceneEntityDocument> documents,
                                    const EntityLoadContext &context, Vector<ECS::Entity> &out_entities);
};
```

`ResolvedAssetSet` 只是一批加载事务准备好的 typed AssetRef/snapshot lookup（GUID → resolved pin/object），不成为全局 cache。不引入第二套实体反射框架。提取目前 SceneAssetHandler 的已有三阶段代码：

1. Preflight：校验 GUID、duplicate、parent、cycle、component schema、physics numeric fidelity、Prefab instance membership、Required deps 可用；全部文档和请求 generation 校验成功后才进入 ECS mutation。
2. Create shells：按原 GUID 创建（Prefab instantiate 则通过现有 remap 生成场景 GUID），不立即暴露给正在运行的系统；保存临时 GUID→entity 映射。
3. Restore components：复用既有类型-specific `ApplyTo`、默认值、enable flags、asset fields、Prefab local identity；资源从 prepared set 取得，禁止隐式同步 Load 或 worker mutate。缺失 optional 只按既有 fallback。
4. Hierarchy：父先子后、sibling index 稳定顺序、`Reparent(..., false)` 保留 local transform，合法 root 使用现有 SceneRoot；失效父按原 eager loader 明确修复规则处理，streaming group preflight 则拒绝不完整组。通过 EntityReference 解析跨实体 GUID；不持久化 runtime Entity handle。
5. Commit：所有组实体和组件/层级准备完毕后，在逻辑稳定点进入系统视图/正常 update；结构 dirty 合并一次（可用很小的 scoped batch mutation 抑制逐次 revision 重建，不修改 ECS 架构）。任何失败在同一稳定点回滚新实体、GUID index 和资源 pin，正常系统不得观察半组。回滚不得删除既有父/其他实体；不得先启动脚本再失败。

提取对称的 `BuildEntityDocument`/`InstantiateEntities` 与现有 PrefabSystem 的 component restore 共用函数；Prefab remap/override/revert 逻辑仍归 PrefabSystem，不强行统一整个 prefab 工作流。M5 不引入 streaming-only serializer 或由 component handler 自行 load。

### 3. 完整场景创建与保存

Eager open：读取 document→收集实际全部实体 Required asset closure（M1/M3 提取）→使用 M3 Load/Acquire 准备→调用统一实例化→建立 scene-level metadata（asset GUID、lighting、HUD、prefab instances）→激活。同步 eager loader 只在明确场景打开边界；不要逐实体递归同步 load。失败保留上一 active scene 或返回明确错误，不留半场景。对既有能容忍缺资源的 eager fallback 保持其明确语义，不把缺失吞为正常 Ready。

Editor Scene 保存：从**明确要保存的编辑实例**捕获完整 SceneAssetDocument，保留原 format、GUID、sibling ordering、Prefab membership、disabled component、HUD、环境、各组件 schema，调用 asset authoring Save 并提交更新后的 document 版本；不从当前 Play clone 捕获；保存成功才更新 saved revision。旧 dirty play changes 不覆盖原文档。热重载 scene document 不自动替换正在运行的 ECS；对已有 Editor reload 行为在明确 reopen/确认无 dirty 的安全点恢复，不悄悄覆盖运行态。

Play/Simulate：编辑全量 Scene 与 Play runtime 独立。保持原 Play clone 语义，优先从当前 editor snapshot/document（包括尚未保存的编辑）构建/clone；使用相同 serializer/component reset 逻辑，保留 GUID 而非 runtime handle。模拟仍保持现有工作流。临时 Prefab Scene 保存/revert/apply 仍从对应实例进行；退役 runtime scene 复用已有 SceneMgr 队列与 render recording join。GameUIService 的 active scene HUD 绑定、Physics/Script teardown 次序保持。

### 4. 为下一阶段保留最小边界

SceneMgr 能创建空 Scene + scene-level metadata，调用 `InstantiateEntities` 对 subset 完成实例化；M5 只需在测试中执行 subset，不在产品新增距离配置。普通 eager path 保持默认。未来 streaming 不会保留另一份完整 ECS 作为“缓存”；Play clone 若启用 streaming 必须在 M7 从编辑快照直接按需创建，不能全量 clone 后逐个删除。

## Validation / Acceptance Criteria

- [x] CPU-only Load<SceneAssetDocument> 不创建 GraphicsContext resource/ECS/script/physics，也不加载实体 Mesh/Material；旧 `.almap` header 可读且 GUID 不变。
- [x] 同一 document 创建两个 Scene，修改/销毁一个不影响另一实例，GUID 各自在本 Scene 解析；render retirement 正确。
- [x] 原场景、Prefab（包含 local identity/override、嵌套层级、disabled components）、Script/Animation/Physics/HUD/Environment/2D round-trip 基线通过；场景保存再加载一致，dirty/save 与 Play/Simulate/temporary scene 工作流保持。
- [x] subset 实例化只创建指定组及必需父，失败不污染其他实体或 GUID index；serializer 不发同步 Load；没有复制第二套 component restore switch。
- [x] Editor 打开/Play enter-exit/Player strict boot、frame capture/visual smoke 和 BuildGraph CPU-only closure 通过；无 `Load<Scene>` 的旧缓存路径；build-debug PASS。

## Outcomes / Next

Scene description 与 instance 分离，普通场景行为不变。当前只验收 M5；完成本地 checkpoint 后停止。后续阶段保持 USER HOLD。

## Architecture Constraints / Target Outcome / Current Milestone

M5 only is authorized. Preserve Catalog owner-only metadata, Registry sole current, M3 single-flight and M4 residency/retirement.
No entity streaming strategy/scheduler, M6 cleanup/diagnostics or unrelated redesign. Preserve GUID/URI/type string Scene and format 4.
Historical restoration baseline: handler published Scene ECS. M5 now publishes pure documents and uses shared instance restoration; current evidence is in m5-validation.md.
Target outcome is all five independent AC above passing on matching new M5 binaries/evidence.

## Milestones / Progress / Implementation Order

Single independent milestone M5 (not split into acceptance stages):
1. Pure document runtime type mapping and Scene handler IO; separate load-time demand from retained Build closure metadata.
2. Prepared transaction-owned asset set; common entity preflight/shell/restore/hierarchy/rollback and symmetric explicit instance capture; Prefab reuse.
3. SceneMgr owns independent instances/document pin+snapshot; eager open prepares closure once, explicit editing-instance save, Play/temporary/retirement migration.
4. Preserve original assertions in migrated tests; add CPU document/no-dependency and two-instance/subset/failure tests; batch Debug then matching native Editor/Player/captures/BuildGraph.
5. Review source/diff/architecture, seal identities/failures/limits, save local checkpoint; stop at M5 without push.

## Decision Log

- EntitySerializer borrows a ResolvedAssetSet prepared at explicit owner scene/Prefab boundary; it never performs IO/Catalog queries/new pin acquisition.
- Prepared asset demand belongs to concrete runtime instance/transaction, not registered document or a second system current cache.
- Pure document keeps full persisted dependencies for Build closure, while document loading does not eagerly load or pin ECS resource closure.
- Scene mutation batches collapse structural/edit revision changes; rollback removes only newly created entities and restores revision/dirty state.

## Surprises & Discoveries

Ordinary sandbox Git worktree inspection cannot enter this external worktree; expanded-permission access confirms status.
M4 documents correctly describe residency only; Scene document/instance separation is genuinely new M5 work.

## Validation

Final build08 PASS; sealed validation08 29/29 (Scene156); retirement08 4 runtime+4 temporary; Editor09 cold/hot and HUD09; strict133/513 and real Player08 normal exit0.
See m5-validation.md for exact source/binary/input identities, independent layers, actual visual observations, failed attempts and limitations. All five criteria and source review passed; independent finalizer3332 checks PASS with local code checkpoint1b8c3c80.

## Known Follow-ups / Outcomes / Resume Protocol

M5 PASS; local code checkpoint1b8c3c80a37fbc34e10b980b7fb0ddcc714fb7c8. STOP AT M5, no push. Read README/progress/this file, current source/diff and M5 evidence on resume. Preserve all prior M4 failures/limits.
M6+ stays unread/unimplemented. Complete only M5, save local checkpoint and stop; never push.

### Final review correction — prepared Prefab lifetime

Before acceptance, review found temporary Refresh probes accumulated Scene-lifetime prepared bundles. Existing bundle ownership now tags actual entities,
sharing group Ref/bindings rather than duplicating pin controls. Initial restore installs under its rollback guard; Refresh preinstalls actual+incoming closure,
borrows it for probes, and narrows actual surviving consumers on success. Actual destruction releases demand; detached/Unpack consumers remain alive.
Partial Refresh failure keeps a bounded latest conservative union, not accumulated history. Narrow refresh/deletion/detach and Animator roundtrip checks are
batched with the fix in successful final Debug08 and matching native08/09 identity. Earlier07 passes are preserved preliminary evidence only.

Final aggregate: F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M5_20261205_01/final-native-acceptance.json; identity: code-checkpoint.json. Later identity records are Markdown only.
