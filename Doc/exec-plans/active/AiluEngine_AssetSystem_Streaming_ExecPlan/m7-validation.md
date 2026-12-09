# M7 implementation and background validation — 2026-12-08

## Purpose / Scope / Non-goals

在当前 master 实现 M7 核心运行时；不进入 M8 UI/Agent 配置交付。按用户要求集中构建，仅运行必要后台测试，不启动前台测试。

## Baseline

- M6 由用户明确放行：USER RELEASED WITH GAPS；既有 full-Editor GBV device hung、视觉/输入及完整交付缺口保持未通过。
- 当前主干既有 WIP 全部保留；HEAD/status 与被修改入口原始副本见证据目录 `baseline/`。
- 证据根：`F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M7_20261208_01/`。

## Implementation / Decision Log

- SceneAssetDocument optional enabled flag 与 EntityStreamingSettings 默认兼容旧场景；正常反射生成链更新 generated 文件。
- SceneStreamingSystem::BuildGroupIndex 按一级根完整子树分组，保留成员 GUID、文档索引和 typed Required 引用；未知/动态组件、冲突策略、孤立 Prefab membership 明确拒绝。
- Bounds capture 使用实际 Mesh 子网格 local bounds 与 TransformSystem 相同矩阵组合；runtime 只读 baked AABB。构建图校验启用流送的场景。
- SceneMgr owns scheduler、document snapshot/pin 和 weak Scene identity；scheduler 不做 ECS mutation。现有 AssetSystem RequestLoad/QueryLoad 负责资源请求。
- Loading+Ready 合计受并发组上限约束；手动 token 带独立弱 owner identity，跨场景旧 token 和重复 release 不影响当前请求。
- SceneMgr 在原 render/ECS joined mutation boundary 批量创建和实际删除；组内 rollback、根 sibling 顺序、Prefab identity 与完整子树保持一致。
- 组件/实际消费者接管 prepared asset bundle，scheduler 释放临时 pins；删除完成前不声明 Unloaded，不强制 Evict/WaitForGPU。
- Enabled Play 从当前编辑文档直接创建空 runtime；Player 直接读取 document，无先全量实例化再删除。Player 显式选择 authored MainCamera source。
- Play 持有原有编辑源的弱身份并校验 edit/structure revision；只向实际创建的组件复制源 Mesh/Material/Sprite 选择，再创建独立 runtime material，保留旧版本及匿名资源。
- Capture 同时检查实际 ECS component type IDs，拒绝 document 未表达的运行态组件进入流送组；不因遗漏序列化字段误判静态安全。
- Scene Header 未归属实体/Prefab 组的 Runtime Required 引用由 Scene globals 准备并持有；Build-only 不加载。已发布 Header 可能汇总实体依赖，重复 GUID 由实际组承担，避免全量预加载。
- Prefab definition 引用归属实例 root 所在组，不成为所有未加载实例的永久全局需求。
- 首个超大组可超出软预算但记录；统计 scheduler、实体创建/销毁和 Scene LateUpdate 总成本。LateUpdate 总成本不冒称独立 Transform/GPU/TLAS 各项精确归因。

## Debug build

集中命令：`cmake --build --preset build-debug --target ALL_BUILD SceneStreamingSmoke SceneAssetSeparationSmoke AssetLoadPipelineSmoke AssetResidencySmoke`。

最终产品及四个测试目标编译/链接通过 `build-debug-05.log`；补齐未知组件诊断 GUID 后 Engine/M7 目标通过 `build-debug-06.log`，
产品同步通过 `build-debug-07-final-products.log`。最终默认 `cmake --build --preset build-debug` **PASS / exit 0**，见 `build-debug-08-final-all.log`。
没有启动 Editor/Player 前台测试。

首次集中构建 `01` 的 ALL_BUILD 部分完成，但新测试的动态 String/const Ref 声明失败；`02` 完成 Engine/Editor/Player/AiluBuild，
测试把 void RemoveComponent 当 bool 失败。`03` 修复测试编译，`04` 仅修 fixture 文件关闭，`05` 验证 Header 依赖修复，`06` 仅补错误 GUID。
这些测试修复只编译对应目标，没有每次重复全量构建；原日志全部保留。

## Necessary background tests

最终 `background-03-final/summary.json` 与根目录 `final-validation.json`：**PASS 4/4，exit 0，无 timeout、stderr、source drift 或 binary drift**。
Editor/Player/Test 的 Engine DLL 与 Engine target 完全同 SHA256；源码身份在 `final-source-identity.json`，二进制身份在最终 background 目录。
最终默认构建结束后 `final-post-build-recheck.json` 再核对源文件/二进制，无漂移；分支仍为 master，HEAD 未改变。

| CPU test | 完成检查数 | 实际验证 |
| --- | ---: | --- |
| SceneStreamingSmoke | 261 | group/static safety、bounds、距离/滞回、manual/cancel/retry/token 隔离、Header dependency、Play source parity、实际 ECS 生命周期 |
| SceneAssetSeparationSmoke | 156 | document/独立实例/subset/Prefab ownership/未保存编辑/Play/Simulate 回归 |
| AssetLoadPipelineSmoke | 1235 | 1000 请求 single-flight、依赖/取消/代数/owner commit/失败、mount/shutdown |
| AssetResidencySmoke | 198 | RAII/group/grace/dirty/edit/inflight/remount/shutdown，20 次 load/evict |

M7 实际 ECS fixture 为 **64 组 × 32 = 2048 实体**，单个 oversized 组为 40 实体；验证创建/销毁计数预算与一批一次 structure revision。
两个组共享已注册/发布的 CPU Mesh/Material：卸一个保留另一个消费，卸两个后 pins 归零，EvictUnused 后 current 为空且 Weak 过期。
Play 保留匿名 Mesh/独立 Material instance、编辑源选定的旧 Mesh Ref，明确拒绝 source revision 变化；无先全量 clone。
距离覆盖属于 scheduler/math 与纯文档 bounds 测试；2048 实体 fixture 使用 Manual，**不是固定相机距离路径、真实帧耗时或视觉性能验收**。
M7/Residency 的 native JSON 在最后报告写入断言前落盘，分别为 260/197；上表使用 stdout 完成数，包含最后断言。

## Surprises & Discoveries

- 审查修复 AlwaysLoaded 初始误标 Loaded、反序列化 Tag 白名单遗漏、异步组到达导致 root sibling 顺序变化、跨 scheduler 请求令牌碰撞。
- `background-01` 的 M7 fixture 文件未关闭即注册失败；`m7-diagnostic-02` / `background-02` 已拒绝 AudioSource，但错误缺持久 GUID。
  最终补齐 GUID 后原拒绝断言与后续检查全部通过，没有放宽 unsafe component 判定。早期失败全部保留。
- 保留原工作区修改，不将本轮累计 git diff 误认作仅 M7 的独立改动。

## Known Follow-ups / Blockers / Outcomes

M7 整体验收仍需要真实渲染/capture、GPU debug-layer 与 retirement 和固定距离路径的性能/视觉证据。本轮后台 CPU 结果不能替代这些门槛。
在以上门槛完成或得到用户明确放行前，保持 M7 IN PROGRESS，不进入 M8；不提交、不推送。

## Resume Protocol

先读 README、progress、m7-entity-streaming 与本记录，核对实际 source/binary identity 及最新测试结果；不重跑未改动且已通过的测试。

## Module consolidation — 2026-12-08

- Purpose/Scope: 用户要求合并流送辅助逻辑到 SceneStreamingSystem，删除独立 SceneStreamingDocument 头/实现文件，更新引用和文档后集中编译。
- Architecture constraints/Non-goals: 不改变 SceneAssetDocument 序列化、驻留、调度或校验规则；不新增文档类型、缓存、兼容壳或测试框架。
- Baseline: 本节之前的 M7 证据对应旧文件组织，不改写其源文件哈希；本轮基线/证据位于 `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M7_ModuleMerge_20261208_01/`。
- Implementation: group descriptor 与三个纯函数迁入 System 模块；移除无状态 index 包装类，统一为静态 BuildGroupIndex/ValidateDocument/BakeGroupBounds。
- References: SceneMgr、EntitySerializer、BuildAssetGraph、SceneStreamingSmoke 均调用统一入口；持久字段仍在 SceneAssetDocument。
- Validation/Outcome: **PASS**。一次集中 `cmake --build --preset build-debug --target SceneStreamingSmoke ALL_BUILD Player AiluBuild`，exit 0；
  随后仅运行既有 M7 后台 smoke，exit 0 / 261 checks。`static-checks.json` 确认实现原样搬移、四处调用点仅改变引用、两个旧文件删除。
  `validation.json` 确认 source/binary drift 0、Editor/Player/Test 的 Engine DLL 一致；新源/产物身份见本轮 `source-identity.json` / `binary-identity.json`。
  不启动前台测试，不重复无关已通过回归；此次仅代码组织变化，无新增行为或验收放行。
- Known follow-ups/Resume: M7 原 GPU/视觉/固定距离路径性能门槛仍未通过，不进入 M8。恢复时使用本节最新证据，旧报告保持历史身份。
