# S1-M2 · 运行观测、查询与固定步物理验收

## Purpose / Scope

将 3D 物理已有能力接入通用玩法运行/验收；不新增物理模拟循环。提供实际状态、3D contacts、受控查询与可验证断言，保留现有 2D 客户端。

## Relevant Files

`Physics3DSystem.*`, `Physics3DWorld.*`, `Physics2DSystem.*`, `Physics2DWorld.*`, `ScriptPhysics2D/3D.*`, `Engine/{Inc,Src}/Gameplay/GameplayRunSession.*`, `Editor/Src/Automation/AutomationGameplayService.cpp`（共享），S0 contract.md。先核对 `Physics3DSystem::Update` 同步和 `DispatchEvents`，现有 GameplayRunSession::Start/Stop/RecordEvent 与 physics 2D subscription。

## Implementation

### 1. 安全的物理快照

实现按需 domain snapshot value type。每个 body 包含 Entity persistent GUID（runtime entity 如无可持久化 GUID 则标明本 run 的稳定 ID）、dimension、configured/created、motion、真实 origin pose、linear/angular velocity、sleep/awake（仅从真实 SDK 状态读取，不从速度猜）、实际 shape/center/dimensions、layer/mask/trigger、diagnostic code、step、world epoch。2D 用真实 2D 值；3D vec3/quat 保留单位和坐标语义。场景 authored 数据与 applied 数据明确区分；不存在/disabled/not_ready/unsupported 不返回默认零冒充真实值。

- 读 `Physics3DSystem` 已有公开接口；缺 sleep 等只增加小型原生只读接口。禁止直接从 render thread/worker 借用 Jolt 指针。
- 只在 Step/dispatch 同步结束后的合法 owner 采集；按 entity whitelist、domain selector、max items、cursor/截断限制。正常运行不做每帧全量拷贝或 JSON 构造。
- 保留原 2D `gameplay.snapshot.entities` 兼容；新字段放 `domains.physics` 或 S0 约定位置。现有 `_state_hash` 不静默改变其定义；需要新 digest 则版本化，并记录 GUID/跨进程确定性限制。

### 2. Contact 与事件

接入 3D Begin/Stay/End 或实际 SDK/World 支持的事件类型（不可凭空生成 Stay）。记录 dimension、self/other GUID、point/normal3、trigger、step、sequence、world_epoch。现有 2D vec2 normal 保留；同一 contact 的 directed event 语义与去重策略明确，断言不能把双向回调算两次不相关碰撞。

复用已有原生订阅与 GameplayRunSession 有界事件存储；如系统只有 per-entity 订阅，新增最小 observer/复制路径，必须处理动态生成/删除 entity、world teardown、Stop、reload 和退出 Play，不能在 SDK worker 回调内访问 ECS/脚本或 Automation。队列截断/溢出显示；查询/断言不能在事件缺失时假 PASS。按需 trace，不默认保存所有接触历史。

### 3. 空间查询与测试控制

`physics.query`（或现有等价入口）选择 2d/3d、raycast / overlap / spherecast（依实际支持），明确最大距离、方向、layer/mask、trigger inclusion、结果数、origin 初始重叠语义、查询场景和时间点。返回 hit GUID/distance/point/normal/initial_overlap，缺失或无 hit 区分 error 与正常 empty。校验 finite 和非零方向，使用现有过滤。编辑态如现有 API 会构造/synchronize World，则必须明确用隔离 preview world 或 owner 合法同步，不能暗中修改 active runtime。

真实玩法通过 Lua 和 `gameplay.input` 执行。若测试需施加 force/impulse/velocity，使用已有原生命令队列，限定 active run、目标 step，返回 queued/applied receipt；不要直接写组件速度绕过物理同步。默认只用 fixture Lua 完成测试控制，避免增加无实际需求的远程修改接口。

### 4. Assertions

新增共享 `gameplay.assert` 领域判定：body_created、velocity/pose_near（有限值+合理容差）、contact/trigger occurred/count（run、step range、entity pair、dimension）、query_hit（直接测试结果或只读 query）。使用 expected/actual/diagnostic；对未知字段、事件截断无法确认、过期 run 返回明确失败。避免跨平台逐位一致承诺。

## Validation / Acceptance Criteria

- [x] 固定步 fixture：零重力/阻尼无碰撞，质量 2 kg，世界力 4 N 每固定步施加，60×1/60s 后速度约 2m/s；按 SDK 积分和误差选定独立 oracle，理论位移约 1m 不当作逐位真值。验证实际 step 及 command consumption 次数。
- [x] dynamic box 落地、static ground 支持、kinematic target、trigger enter/exit、layer/mask 过滤、raycast/overlap/spherecast（按支持范围）；真实 3D 法线含 Z 分量的 case，证实没有丢维度。
- [x] disabled/delete/reuse entity、切场景/Stop/重复运行、事件截断、未同步读取、非法查询均有测试；旧 handle/旧 epoch 不误命中，2D 正常响应兼容。
- [x] 有意错误 Layer/Mask 或不支持 collider，断言失败并报告具体原因，修复后同一 replay PASS；不能通过改阈值或隐藏事件使测试通过。
- [x] 运行 3D、2D、Script、GameplayRunSession/Automation 相关 smoke，至少一次真实隔离 Editor/MCP `gameplay.*` 回放，保存 receipts；build-debug PASS。

## Outcomes / Resume Protocol

交付 snapshot/event/query/assertion 领域代码和集成 glue 请求；记录真实 API/schema、边界、订阅清理证据。独立 commit 后更新 progress，M2 PASS 才进入 M3。


## M2 source-only checkpoint · 2026-12-05

Owned checkpoint89b72a0bb28677e6109e3d9fbdff2c44012714ee, parent89d24c21. NOT_COMPILED / NOT_RUN, M2 NOT PASS.
Eleven domain source/fixture paths only. Original dirty documents and managed presets remain unstaged; no shared source or generated file edited.
Native approved observer route: Integration S1-M2.md / approvale6cc228a; existing bounded map, canonical once-per-pair, old perentity semantics retained.
ObserveContacts(handler,token), Unsubscribe, Stop observer invalidation/Clear/Clone; 3D snapshot SDK sleep/velocity/pose/epoch and no-sync query methods;
2D actual SDK state/shape geometry with engine-owned epoch; AutomationPhysicsService Snapshot/Query/Assert trustedScene adapters.
Fixture Test/PhysicsObservationAutomationSmoke.cpp takes fresh output, is CPU-only/no Application/GPU, real ResourceMgr/Runtime/Scene(false)/PrePhysics probe.
Covers numeric force, real3D/2D applied/query state, no-sync, staleepoch/fullEntity/reuse/disabled, layerfailrepair/bounds, canonicalZ/contactEnd/delete/Stop/Clone/self-unsubscribe.
Static formatting only changed ranges160 columns with shortif/loops disabled; diff checks PASS. No behavioral outcome asserted.
Receipt: F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-physics/m2-checkpoint-20261205T055723Z/receipt.json.
Integration notified to import this exact checkpoint privately and implement self-contained approved shared Session/GameplayService/CMake/architecture delta.
Next: prepare real publicMCP replay driver while waiting for precise shared schema/delivery, then batch affected Debug/CPU verification. No M3.


## M2 static follow-up and public replay preparation · 2026-12-05

Owned follow-upa994440b7bf099f599d3a247f1016af89d98c267 (parent89b72a0) remains NOT_COMPILED/NOT_RUN.
Snapshot explicitly marks unsupported2D authored polygon/chain instead of claiming configured, and preserves separate actual prior SDK geometry; regression added.
Test/PhysicsObservationMcpChecks.py and own client --observation-checks prepare real input-driven Lua force/step/query/assert/layerdefect-repair/repeat-run/contact checks.
Python parse/160-column checks passed, no live run performed. Assertions use Integration's chosen per-item run_id/scene_guid/step_index/scene_revision.
physics.query separately uses top-level run_id/scene_guid/expected_step/expected_scene_revision plus domain world_epoch.
The planned temporary actor workflow uses public Edit transaction and normal Undo cleanup, with independent savedScene byte preservation.
Integration notified to import both checkpoints before its first necessary combined build. No owner build or resource lock acquired; shared implementation/SHA still pending.


## M2 trace completeness follow-up · 2026-12-05

Integration requested explicit observer-token proof and real2D event-loss visibility during shared Session review.
Owned source-only8caba3b29cfe276b80bdf0f0131d825857a68aad (parenta994440b) adds IsContactObserverActive(token)const and GetEventLossCount()const.
Stop/restart within same3D world cannot silently lose the observer. 2D invalidshape/missinguserdata actual dropped-event paths increment epoch-local counter;
Initialize/Shutdown reset baseline; no event storage/scan or old payload/dispatch change.
Fixture proves normal sensor Begin/no-loss, actual destroyedshape End loss, newepoch reset and sameworld observerStop invalidation.
Missinguserdata branch is source-checked only: Physics2DWorld privately owns SDKuserdata and exposes no legitimate external corruption API.
No production fault hook or SDKhandle exposure was added to manufacture branch coverage; Integration informed of this distinction.
All three owned checkpoints remain NOT_COMPILED/NOT_RUN. PublicPython cleanup now writes an oracle even on cleanup failure (parse only).
CurrentHEAD8caba3b2; originaldirtydocs/presets/index preserved. Integration must issue exact self-contained shared SHA before owner batch validation.


## M2 pre-build static closeout · 2026-12-05

CurrentownedHEADc935d579da411c95567572415af1bdf306619c1b (parent8caba3b2), NOT_COMPILED/NOT_RUN.
Removed new unused helper, reject meaningless cross-kind query fields, added refusal oracle. Native/shared API signatures remain stable.
Publicdriver numericassertions now require shared units m/s or m; query_hit dimension stays inside query; each assertion carries actual run/scene/step/revision.
Launcher optional milestone=m2 only changes output prefix; defaultM1 unchanged. Python cleanup always retains oracle, uses standardUndo/save and savedScene hash check.
Integration accepts missinguserdata branch source-only review because no legal external route exists; actual destroyedshape-loss path has the runtime oracle prepared.
Original dirtydocs/presets preserved. Await precise shared commit and resource coordination; no standalone intermediate build while shared candidates are incomplete.


## M2 final pre-build fixture / run identity contract · 2026-12-05

CurrentownedHEAD99518cca58cdc67c2235d8c11533321e543922d1 (test-only parentc935d579); production/API unchanged, NOT_COMPILED/NOT_RUN.
Before first batch, CPUfixture now includes mandatory real Dynamic-on-Static landing, SDK sleep then awake-at-rest, Kinematic target pose and trigger traversal Begin/End.
Shared candidate source review found caller run_id reuse could alias stale predicates; Integration selected additive unique status.run_instance, preserving old run_id values.
New physics.query and each new assertion copy actual run_instance and retain existing run/scene/step/revision guards; helper APIs unchanged after shared strip.
Reentrant new-domain snapshot/query/assert during an active step was also raised to Integration for explicit safe-point guard and actual PrePhysics callback regression.
Publicdriver mirrors run_instance/units contract and saves only its newly created script asset with inspected revision, then standardUndo/save restores Scene bytes.
All checks remain source/static only; await exact approved shared source and one batched validation. M2 NOT PASS, M3 NOT_STARTED.


## M2 independent review repairs before first build · 2026-12-05

CurrentownedHEADadcc4203ed544c4af1a4b50cf18b43fc1ddfdf10; parentb6558086, parent99518cca. Still NOT_COMPILED/NOT_RUN.
Integration confirmed Near could match retained old SDK state despite unsupported/configured=false. b6558086 requires current configured+available;
existing unsupported2D fixture now has velocity_near and pose_near negative oracles. Public gameplay.input aligned to existing {type,value} input envelope.
Integration also found ordinary whole-world observer exceptions escaped after draining events. adcc4203 matches existing perentity Impl.Report isolation,
continues later observers/perentity, and preserves bad_alloc capacity Stop path. Realcontact firstthrow/laternormal/legacylistener+diagnostic oracle added.
Format/diff/static checks only PASS; no behavior claim. Integration notified to import both before its first combined build. API signatures unchanged.
No shared source/glue applied yet; first compilation awaits completed self-contained shared approval and coordinated CPU window. M2 NOT PASS/M3 held.


## Current M2 resume entry · 2026-12-05

[M2-RESUME.md](M2-RESUME.md) now holds current HEADb6f341139e7a5b5865c89ebedddbfd0431c8fc97, dirty/provenance, actual external compile failure and exact next work.
The coordinator's temporary global-stop notice was explicitly rescinded by the user: only Integration stops; S1 continues its earlier authorized M2.
The disabled3D/enabled2D compatibility repair is now implemented source-only, with a positive actual2D body/velocity oracle; all owner M2 build/runtime remains NOT_RUN.
No approved M2 shared SHA exists/applied. Await a next/resumed Integration owner for shared delivery; do not self-edit Session/CMake or treat private dfbd as approved.
M1 PASS, M2 IN_PROGRESS / NOT PASS, M3 NOT_STARTED. All original dirty documents/presets remain preserved; no own process/resource is held.


## M2 owner validation freeze — 2026-12-05 HKT

**M2 REVIEW_PENDING / NOT PASS; M3 NOT_STARTED.** Test checkpoint9755b8adef91f6306ab85b997f83877935fc1e41.
Approved shared62feb0900a714aef52eeaf92b8d830dc088ce906, parentb6f34113, applied -x as592d57af7dc1a6141e81f0b7b5a0ad29d32fde54.
Exact9sharedblobs/normalized hashes/patch SHA verified;9preexistingdirtyfile bytes preserved. No temporaryglue/newAnimationUIdependency.
Successor Integration01a24516-f763-7c92-af0b-d8528084f452 owns finalgate; it reviewed private evidence separately from this owner validation.
Own wrapperCheck PASS; one build-debug batch Editor/PhysicsObservationAutomationSmoke/GameplayPhysicsObservationSmoke/Physics3DScriptSmoke PASS/exit0.
Fresh domain379/0/exit0; realLua queries/control/contact begin1/stay129/end1/unload/weakScene smoke exit0; hiddenSession88/7cases naturalexit0.
Unique ownEditor PID39500 publicprimary PASS: two60step4N/2kg Lua runs, independent0.05damping expectedv1.9499897967653237,
actual1.9499894380569458; actualLayer31 failure→normaltransactionrepair→same replayPASS; staleidentity/step/epoch; singlecontact normal3Z/count.
SameEditor focused public PASS: realStop/Start equalcaller/Scene/step1/revision16,instancesdifferent; freshquery/body pass,onlyoldinstance rejects.
[]none preserveslegacyentities/hash;maxitems1truncated/0invalid;actual121steps/128events makescount0 failphysics_trace_incomplete(reason=truncated).
First focused driver incorrectly JSON-parsed the expected plain-text MCP error; retainedparserFAIL; test-only parsingfix and focusedrerun PASS.
All3C#MCP processes naturalexit0/no force. Editor naturalexit0/session archived/absent. OriginalMain.almap hash unchanged:
87b6414a73381784a7a11da3fa785bb90e5d5cfdf3d673bf3d2b6af0c8c8618f. NormalUndo/save removed fixture actors; focusedrun made no authoredmutations.
All own CPU/GPU/Desktop resources released. Compiled/runtime source592d57af; subsequent9755b8ad is only2Python test/driver paths, no rebuild.
Exactfreeze F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-physics/m2-approved-shared-20261205T074532Z/final-review-freeze.json; publicoracles/rawreceipts/lifecycles/retainedparserFAIL F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-physics/m2-live-20261205T0754522133.
Engine SHA256df2119d1aa9e97203e524b34d4fff2b0bc4ba60502ea58501970e878c58fe4a6;
Editor SHA2569c2863240d28318316067410437f7f5ee538a35d3ad8bb9535bccba93842a8c0.
This is scoped newM2 Debug/native/MCP evidence; historical0f SOURCE_EQUIVALENT_NOT_BINARY_IDENTICAL is not reused forM2.
No repeatdefaultDebug/463/84/13/M1visual/capture/Cook/Player/S4claim. Missing2Duserdata branch is explicitly source-reviewed NOT_RUN;
actualdestroyedshape-loss runtime oracle passed. FinalIntegrationgate required; do not startM3.


## Final Integration M2 gate — 2026-12-05 HKT — PASS

**M2 PASS, validation_context=approved_shared_commit.** Approval commit b291e269353445962fd4c930d24f7e7c82bcb498,
Integration integration-reviews/S1-M2.md final section. Accepted delivery f3e0a0d06e92cbb2b9473f0b30dade62eecc7392;
compiled/runtime source592d57af7dc1a6141e81f0b7b5a0ad29d32fde54; publicdriver9755b8adef91f6306ab85b997f83877935fc1e41;
shared origin62feb0900a714aef52eeaf92b8d830dc088ce906. Independent review checked24source/8binary/13receipt/3MCP lifecycles,
9sharedblobs, actualsavedMain/sessionabsent/index/managed. Exact independent receipt F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/s1-m2-final-review-20261205-01/receipt.json.
All evidence limits and historical FAILs above remain. No binaryidentity, visual/capture/Cook/Player/S4 expansion.
All own resources released; no new tests/build after review. This final documentation update does not change compiled/runtime context.
M3 dependency gate is cleared, but M3 remains NOT_STARTED and its document has not been loaded in this chat.
The latest direct user request names M2 and says to proceed according to plan. No explicit human post-PASS M3 stop/reapproval requirement was found; M3 is simply not started at this checkpoint.


## Scope-source clarification — 2026-12-05 HKT

Earlier wording requiring another human phase instruction after M2 PASS was the owner agent interpretation, not an explicit human stop command.
The actual direct request authorizes M2 and says to proceed according to plan; milestone rules prohibit advancing before PASS, not after it.
Integration is checking overall-plan authorization. Its latest request is evidence-only, so no M3 document, implementation, build or test was started in this clarification turn.
