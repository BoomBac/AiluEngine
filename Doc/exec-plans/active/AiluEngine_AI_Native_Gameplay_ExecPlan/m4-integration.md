# S4-M1 · 逐分支集成

> Owner：Integration Agent。三个领域分别通过后可进入集成队列；本 gate 全部 PASS 后才进入 S4-M2。

## Purpose / Scope

证明三条领域能力同时存在时可共同工作、无共享接口回归、无需引擎源码修改即可生成和修复一个真实小型动作游戏。集成不是简单消除 Git 冲突；必须验证持久化、运行、UI、脚本、构建闭包、真实公开 Automation。

## Relevant Files

根 progress / contract.md / 领域 progress 与 integration requests；`Editor/Src/Automation/*`、`Engine/{Inc,Src}/Gameplay/GameplayRunSession.*`、共享 Component/serializer/asset/build/script/generated/CMake；`Doc/architecture/{content-authoring,e2e-game-acceptance,physics3d,game-ui,asset-system,reflection-codegen}.md`；现有 `E2EGameAcceptance`、`Test/RunE2EGameMcpSmoke.ps1`、`Test/GameUI*Smoke.cpp`、`Test/Physics3D*Smoke.cpp`、实际动画与 Automation smoke、BuildAssetGraph/Cook/Player smoke；现有 Capture/Frame validation skill。

## Implementation · 逐分支集成

### 1. 输入与审查

每个领域所有 milestone PASS 后可进入集成队列，不必等待其它两个完成。收集：共同 base SHA、分支 head、milestone commits、scope diff、integration requests/approved glue、测试 target/日志、known limitations、维护者指南。检查 `git diff --name-only <base>...<branch>` 和 `git log --oneline <base>..<branch>`；逐项核对 allowlist、临时 patch 恢复、CMake bridge 未提交、生成文件正确来源、资产 fixture 合法授权、无缓存或 SDK。

优先按 Physics → Animation → UI 的可用顺序（若完成顺序不同可调整，避免人为阻塞）；共享接入由同一集成者串行。不要对未完成的任务分支 rebase/reset。若领域依赖 approved shared commit，检查 patch-id/实际内容，避免重复 cherry-pick。建议每领域建立独立集成 commit + 对应公共 glue commit，保留可 revert 边界；若采用 merge，必须先预检不会携带临时变更。冲突处理只解决真实接入，不在 merge 中顺手重构。集成分支/目录必须干净或由维护者明确允许；不能覆盖用户主树未提交改动。

### 2. 公共接入收敛检查

- `AutomationContentService` 中 animation/widget kinds 只做薄分派；`asset.create`、`asset.inspect`、`asset.patch`/领域方法和 recipe 引用均走现有权限/事务/save/AssetDB。不要把领域 parser 全塞回共享大文件，也不要重复实现通用 registry。
- `AutomationReadModel`/反射：3D/Animator/Scene HUD 等组件注册真实，普通字段一致，禁止任意内部字段写入。验证新组件创建/disabled/Clone/Prefab/serialize/reload。
- `GameplayRunSession`：保留单一固定步入口；2D/3D contact、Animation/UI trace 生命周期互不覆盖。事件保留原 2D normal 格式；3D normal 保全 Z，默认 snapshot 兼容；typed domain selectors 有界。Physics/Animation owner 同步、UI layout/frame revision 明确。Stop/reload/失败路径清空各 observer/queue，不能在 render/SDK worker 中写 ECS。
- Lua、AiluHeadTool：统一登记必要 façade；正常生成头/源/声明，不手改 gen 文件；NoLua 编译如受影响需覆盖。共享生成文件由集成者重新生成。
- `BuildAssetGraph`/asset handler：Widget/Style/Template/AnimationClip/BlendSpace/Controller/Skeleton 真实资源闭包；动态资源额外登记，保存格式/版本和 GUID 稳定。Editor-only preview 内容不进入 runtime 包。
- UI 基础设施影响 Editor 时回归 Light/Dark、Dock/Input/Layout；非本轮范围的压力点登记 follow-up。Engine/Player 不依赖 Editor/AI SDK。

### 3. 每个分支的集成 Gate

合入后执行最小相关 target/smoke，再完整 `cmake --build --preset build-debug`；对已合入领域及共享能力做相邻回归。使用集成者指定的独立测试项目/runtime/config/MCP session 和 artifacts，GPU/Desktop 独占。若主工作树仅负责集成而运行使用独立 staged runtime，记录实际 executable/build SHA，不能误测旧二进制。

验证至少包含：2D/3D 物理、动画状态机与资源、GameUIRuntime/InputScaling/UIAnimation、Lua regression、Automation 事务/反射/固定步与旧 E2E（实际目标按 S0 contract 确认）。早期 Mario/Space Shooter 的历史 fixture 若资产不可获得需按现有机制提供合法 fixture 或明确 blocker，不更改 oracle 伪造 PASS。存在用户批准跳过非必需项须标 USER_SKIPPED；必需 gate 仍需完成。

失败保留日志与失败 SHA，回滚该领域集成或修复共享 glue，保持其它通过领域；不得通过降低阈值、隐藏错误或跳过回归推进 S4-M2。

### Validation / Acceptance Criteria (S4-M1)

- [x] 三个领域功能及批准 glue 均已合入；共享修改审查通过，无临时 patch/preset/缓存/旧环境文件入 Git。
- [x] 每分支合入有独立源码审查和明确 merge SHA；依用户合批授权执行最终全量 build-debug、领域/相邻回归及三领域集成测试，实际二进制与编译 commit 对应。
- [x] Automation schema/旧 2D 客户端/原有 asset kinds/Undo/权限与错误兼容；新类型真实可创建、保存、reload、绑定；no unexpected compile/link/runtime errors。
- [x] 真实 Editor/MCP 连接正确项目，三领域 API 同时可 discovery/call；事件、step、frame/revision 契约正确；无旧 run 事件与 stale handle。
- [x] 根 progress 记录 S4-M1 PASS、每分支合入 SHA、shared request 处置、证据与剩余非阻塞事项。然后才进入 S4-M2。

## Outcomes / Resume Protocol

记录三个领域的合入 commit、共享 glue、实际 schema、构建/回归证据与未决事项。S4-M1 PASS 后读取 [m5-game-e2e.md](m5-game-e2e.md)，未通过不进入 E2E。恢复时读取根 progress 和本文件，核对集成分支实际 HEAD、当前领域及已完成证据。


Final gate: PASS_FORMAL_INTEGRATION at compiled2cde8e3a. See integration-reviews/S4-M1.md and R/s4-m1-final-review-20261205-01/receipt.json.
User batching adjustment avoids intermediate per-branch full builds; no such unexecuted builds claimed. S4-M2 follows only this completed gate.
