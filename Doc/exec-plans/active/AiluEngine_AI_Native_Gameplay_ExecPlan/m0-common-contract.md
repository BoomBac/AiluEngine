# S0-M0 · 公共契约、基线与并行环境

## Purpose / Scope

由集成者在三个领域 Agent 启动前完成。只锁定现有扩展点、必要的最小接入代码和隔离环境；不在本阶段实现领域功能。输出可消费的共同基线、任务 allowlist、接口约定和实际环境证据。

## Relevant Files

`AGENTS.md`, `Doc/architecture/{index,content-authoring,e2e-game-acceptance,scene-ecs,asset-system,reflection-codegen,threading,physics3d,game-ui,ui-layout}.md`（按必要性读），`Editor/Src/Automation/{AutomationContentService,AutomationReadModel,AutomationWriteService,AutomationGameplayService,AutomationAssetService,AutomationReflectionService}.cpp`，`Engine/{Inc,Src}/Gameplay/GameplayRunSession.*`，`Scripts/Parallel/{PeripheralWorkspace,Peripheral.Common}.ps1`，CMake、相关 smoke targets。

## A. Audit 与共同基线

1. 检查 `git status`、实际 HEAD/submodules、当前分支/dirty changes。远端分析基线仅参考；不强制回退。若主树不干净，从维护者认可的已提交 SHA 建集成分支，或由维护者先提交必要改动；不自动 stash/clean。记录本地差异。
2. 调查实际 `automation.list_methods`/schema（可在现有隔离 baseline Editor 运行；若资源不足先源码列方法，M0 gate 仍需完成实际 smoke）、`asset.create`/recipe kinds、`asset.inspect`、组件描述符及反射 fallback、Undo/保存/资产 revision、错误代码、批处理限制。查找已有等价能力并列 `Existing / Extend / New`，避免重复接口。
3. 查明确切 `GameplayRunSession::Tick` 的 owner/thread、固定步序、动画同步点（WaitFor/事件生命周期）、3D contact dispatch、UI layout/update/render 边界、现有 capture receipt。确认 seed 只是 metadata 或确有 PRNG 控制；不要夸大 determinism。找到实际 test/CMake target 与 fixture 路径。
4. 检查 existing 2D、3D、Animation、GameUI smoke 与自动化 E2E baseline。只跑最小相关集合及一次 build-debug，记录任何既有失败及是否阻塞。受影响的已知失败不能假定无关，需用户确认范围；没有运行证据不写 PASS。
5. 为下述约定生成 `contract.md`（短而具体，不复制此文件），锁定真实 method/field names、共享接入位置、所有权、具体测试 target、事件时间语义与 schema version；在根 progress 记录差异。必要时实现最小共享 seams 并测试现有行为不变。共同基线必须包含计划和契约。

## B. 公共 authoring 契约（建议，按现有协议收敛）

- 使用现有 `asset.create` 入口追加 `widget`、`animation_clip`（以 Sprite clip 为先）、`animation_controller`、`blend_space`；组件操作复用 `scene.add_component/set_property`、`editor.preview_transaction/apply_transaction`。必要时增加领域 `*.patch` / `*.validate` 方法或通用 `asset.patch` 的有类型分派，三者不要各做一套相同的保存/权限/引用校验。
- `game.recipe.*` 基线有独立 kind 限制，不能仅扩展 `asset.create` 就声称 recipe 支持。优先通过已有 `asset_refs` 引用先创建的真实资产；若扩展 recipe kind，必须复用同一领域 planner/validation，并保持原 recipe idempotency/rollback。记录这一轮最终选择（默认不扩大 recipe parser，E2E 允许分两步）。
- Asset path 仅允许合法的 `project://`，资源引用使用已存在的 GUID/URI，经 `ResourceMgr` 加载/类型检查；`$id` 仅在实际 recipe/planning scope 解析。拒绝 traversal、错误类型、缺失/重复名字、非法浮点、未知字段及无效枚举。可选字段有明确默认；缺失不等于零。普通反射字段尽量复用 metadata 和现有 setter，特殊结构调用领域 edit API。不要将 runtime pointer、private index、派生 hash 暴露为可写字段。
- 创建失败不得留下半创建资产、sidecar 或 AssetDB 条目；patch 先建立 working copy/验证完整结果，再 commit，保留资产 GUID/未改 element IDs 和用户数据。复用 existing `expected_hash`/revision/dirty-conflict、Undo 及安全写权限。若旧接口无 revision，最小新增前置条件而不是另造版本系统。磁盘多文件操作非天然原子，必须在失败中明确 rollback_failures。打开的资产编辑器有 dirty working copy 时，不静默覆盖，复用 session 或返回 conflict。
- `validate`/preview 不保存、不污染 active scene、Undo 栈或 live runtime；输出 diff/diagnostics，后续 apply 重新检查 revision；仅授权范围内写入。非 Undo 的资产写入按现有风险分类及审批，不能用 safe-write 绕过 destructive 行为。

## C. 公共观察 / 测试契约

优先 `gameplay.snapshot` 扩展可选 `domains`（默认保持旧响应）+ entity GUID whitelist / widget selector / max budget；领域 inspect 可在非 harness 的正常编辑/运行模式独立工作，但需明确数据来源。建议输出：

```json
{
  "schema_version": 1,
  "run_id": "run-...",
  "step": 120,
  "scene_revision": 12,
  "domains": {
    "physics": {"available": true, "bodies": [], "diagnostics": []},
    "animation": {"available": true, "animators": [], "diagnostics": []},
    "ui": {"available": false, "reason": "layout_not_ready"}
  },
  "truncated": false
}
```

兼容：保留已有 `entities/events/status/state_hash` 等字段及 2D normal 数据。3D 事件使用新增带 dimension 和 normal3 的结构/字段或明确版本化结构，禁止悄悄把旧 normal 从 vec2 改成 vec3。统一诊断最小字段 `code/severity/message/target`，可选 `property_path/expected/actual/suggestion`；复用现有 AutomationResult/error codes，稳定 code 供 Agent 使用，人类文案可变。区分 unsupported / not_ready / not_found / invalid / conflict / truncated / capacity。分页、最大项数及 cursor 语义需明确，不能把截断误判为对象不存在。

- Snapshot：值拷贝；owner thread 安全点读取，不持有内部 SDK/ECS/UI 指针。Physics 采集在同步 step 后，Animation 在参数消费/求值完成并 join 必要 jobs 后；UI 在对应 UI Tick/Measure/Arrange 完成后，并注明 layout/frame revision。未完成时返回 `not_ready`，不能从 RPC handler 中直接推进 Scene 或 render 函数来伪造同步。
- Event：复用 `GameplayRunSession` 有界事件；明确 step 是产生/消费时机、序号、domain、entity/widget、type、payload；3D 订阅和动画/UI trace 正确注册/解绑；环形溢出、丢失可见。正常运行无 observer 时不额外逐帧采集或 stringify。trace 只采集批准的有限对象/时间范围。
- 运行控制：优先 `gameplay.input` 和真实 Lua 玩法；必要 `physics.query`/`animation.preview`/`ui.interact` 通过原生入口。对正在运行的对象的直接测试命令若需 queue，明确目标 step、receipt、实际 applied step；不越过 GameUI 输入路由或物理 owner。
- 断言：复用 `gameplay.assert`，新增少量领域 typed assertion 或安全的快照字段比较（不是通用表达式解释器）。明确 comparator、有限数值、容差、单位、缺失/截断失败及 `expected/actual`；避免把 64 位 ID/hash 转 double。保证 run identity/scene/step 匹配，读取过期快照失败。现有断言行为保持。
- 不需要为 snapshot 构建跨领域 ECS；优先各自领域函数填值，共享 session/editor adapter 按需汇总。只在实际需要时提取重复 helper。

## D. 最小共享接入与隔离准备

- 在 contract.md 写具体共享文件、谁实现、如何注册。例如 ContentService 可薄分派至 `AutomationAnimation*`/`AutomationUI*` 的 create handler；ReadModel 可由领域函数向现有 descriptor registry 注册；GameplayService 只组装 JSON 和调用现有领域接口；Engine session 只处理时钟、采集 hook/trace 生命周期，不依赖 Editor。
- 若领域函数尚未存在，S0 不造假成功 stub 或强制全编译依赖。可先保留清晰的批准 glue 边界，在各领域验证时使用协议中的临时 patch；如确需空实现，必须返回 unsupported，S4 前确认真实实现替换。避免预先实现三套复杂注册系统。
- 锁定本计划、共享契约/必要 seam commit 后运行 `PARALLEL_PROTOCOL` 第 3 节，分别创建/Check/Configure 三个 worktree。确认 manifest 的 baseline 等于共同 SHA、依赖快照只读、所有可写目录不同。生成启动提示指向本计划，不误启动旧外围任务。
- 至少每个 worktree 执行一个能证明其构建输出和生成工具隔离的实际 target，检查各自 binary/cache 路径；代表性完整 build-debug 证明共同基线。每个 worktree 按需构建实际 Editor 及 MCP（不要求三份重复全量编译），三个 worktree 的运行/MCP 路径校验与最小实际连接测试分时完成，检查 tools/list/项目身份。不能连接则记录 blocker 并修正，不能只用静态路径推断通过。

## Validation / Acceptance Criteria

- [ ] 本地实际基线和变动已记录；所有文档/公共契约 commit 已进入三个 worktree 同一 HEAD。
- [ ] `contract.md` 含实际方法、字段、版本、权限、资产引用/冲突、snapshot 生命周期/同步点、事件 schema、测试目标、glue 策略；各领域无未决必需契约。
- [ ] 现有 Automation/Gameplay/Scene/Asset 相关最小 smoke 和 build-debug 有真实退出码；既有失败已处置/记录，无假 PASS。
- [ ] 三个 worktree `Check` 成功；build/cache/SDK/生成代码/runtime/项目/MCP 验证按路径和实际运行证据确认，无跨任务写入。
- [ ] 共享接口如有新增，旧调用行为和错误语义保持，unsupported 不返回虚假成功；Engine 不依赖 Editor。
- [ ] 根 progress 记录 S0-M0 PASS、共同 SHA、suite/manifest、证据路径和 3 个任务启动路径。全部完成后才释放并行开发。

## Outcomes / Resume Protocol

输出 contract.md、根 progress、必要共享 commit、环境 manifest 与检查报告。恢复时核对 baseline/环境和已完成小节，未全部通过不派发领域开发。若工具脚本需改，修改限定于 plan 路径/任务指引，保留旧接口与原环境校验，并以实际 suite 验证。
