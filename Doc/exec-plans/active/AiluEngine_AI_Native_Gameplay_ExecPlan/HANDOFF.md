# Integration Agent Handoff · AI Native Gameplay

> **最新协调者入口：[HANDOFF-20261205.md](HANDOFF-20261205.md)。三个领域已按用户要求停止；本文后续全部是早期历史快照，不作为当前执行指令。**

> **Historical handoff snapshot. Current state now lives in [progress.md](progress.md), [shared-m1-repair.md](shared-m1-repair.md) and current integration-reviews. S3 M1 has since passed at270b7c5a; S1/S2 remain pending. Shared bundles have been released. The earlier missing-controls visual claim below was withdrawn after raw PNG review. Do not restore this snapshot or replay superseded patches.**

> 2026-12-04 交接快照。用户要求本轮审批完成后交给更强模型协调，不再扩展实现。先读本文件，再按链接只加载需要的细节。
> 后续新消息：[S3-post-handoff.md](integration-reviews/S3-post-handoff.md)：新 negative delta 待审批（hash 3584d560…）；Dark 预览非文字控件丢失，ObjectId guard 正在配对验证，尚无修复结论。
> **S0 PASS；S1/S2/S3 的 M1 都没有 PASS；没有执行 S4 集成。** 临时 glue 获批 ≠ 编译/行为通过 ≠ milestone 验收。

## Purpose / Scope / Non-goals

接任 Integration Agent：公共接口协调、共享文件修复、请求审批、领域交付审查、逐分支集成和最终 E2E。
本轮完成了 S0 环境和当前 M1 请求审查；交接后优先解决已有 blocker，复用领域已实现内容。
不要重写三个领域功能、降低必做范围、提前执行后续 milestone，或把 WIP 分支当已集成。主树其他任务 dirty changes 不属于本计划。

## Architecture Constraints

遵守 AGENTS.md、README/PARALLEL_PROTOCOL/contract；Engine 不依赖 Editor/Automation/MCP，不新增 AI runtime 或通用注册框架。
共享 Scene/Component/serializer、Automation dispatch/transaction、AssetEditor、AssetHandlers/BuildAssetGraph、CMake 等归 Integration；领域目录仍由各 Agent 独占。
代码 160 列及仓库命名规范；正常 AHT 生成，不手改 generated；仅 build-debug；相关改动尽量合并后一次编译；最小充分验证。
固定步不是 UI layout ready；Animation 采样/jobs/event 生命周期、旧 2D normal 兼容和权限/版本边界按 contract，不重新发明协议。

## Baseline / actual workspace state

| 用途 | 实际路径 | 分支 / 当前检查点 |
| --- | --- | --- |
| Integration 文档/共享 owner | F:\AiluEngine\Worktrees\ai-native-gameplay-integration | codex/ai-native-gameplay-integration；审批 HEAD 6721ac8c3b9966bcb44ae5ef5595cad926433869，本文随后另作纯文档提交 |
| Physics | F:\AiluEngine\Parallel\ai-native-gameplay-20261204\worktrees\native-physics | codex/ai-peripheral/ai-native-gameplay-20261204/native-physics；2c913265ddbee99e00b2aee71440259a262ac85a |
| Animation | F:\AiluEngine\Parallel\ai-native-gameplay-20261204\worktrees\native-animation | codex/ai-peripheral/ai-native-gameplay-20261204/native-animation；069a8c98230d8b84dce116e818ec0cb4379404f0 |
| UI | F:\AiluEngine\Parallel\ai-native-gameplay-20261204\worktrees\native-ui | codex/ai-peripheral/ai-native-gameplay-20261204/native-ui；HEAD 8d2c21e7，功能仍未提交！ |
| Integration 自有验证环境 | F:\AiluEngine\Parallel\ai-native-gameplay-20261204\worktrees\integration-shared | codex/ai-peripheral/ai-native-gameplay-20261204/integration-shared；187c0ffd8805412e4a0dd37501664d2423796684；仅 New/Configure，未构建 |
| 用户主树 | C:\Users\BoomBac\OneDrive\AiluEngine | master；974fa4a2fed7ed33bf9318813ef369d72138f5bf；大量其他任务 dirty，不要 stash/reset/clean/覆盖 |

S1/S2 各只有两项工具管理 presets 脏状态；S3 快照有 16 项修改/未跟踪，其中领域功能和批准 001 的两个共享文件都在工作树。
S3 的 HEAD 仍为 S0 不代表没做工作。特别保留 WidgetAsset.cpp、WidgetEditing.h、AutomationUIService、WidgetEditor、测试/进度及 proposed-glue。
完整状态快照：`F:\AiluEngine\TestArtifacts\AI-Native-Gameplay\integration\handoff-20261204-snapshot.json`。Agent 可能继续更新，恢复时重新核对。

环境原始基线 `ef80579663a948b9a581e9a509fd10f51fcb86af`；共享测试 include 修复 `005b88504ad15d6edbeefbc6662e7ec2f20b614a`；S0 release `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`。
suite baseline 保持初始值，不要求实际 HEAD 回退。原 `s0-release.json` 是 S0 冻结证据，后续分支已有 WIP/审批提交，不再要求所有 HEAD 相同。
Integration 在交接前没有未提交生产改动；最近提交只有审批文档/未应用 patch。未合并到 master、未 push、未删工作树。

## Target Outcome / Milestones / Current Milestone

| 阶段 | 状态 / 下一 gate |
| --- | --- |
| S0 | PASS；公共契约、三领域隔离、基线测试/实际 MCP 已完成 |
| 当前共享协调 | 本轮审批落盘；S1/S2 有实质 NEEDS_CHANGE，S3 仅临时 glue 验证获批 |
| 各领域 M1 | S1/S2 BLOCKED，S3 IMPLEMENTING/VALIDATING；均不得进入 M2 |
| S4 | NOT_STARTED；领域通过、代码审查后才逐分支集成及联合 Cook/Player/E2E |

接手模型要把现有 blocker 变成有测试、有 provenance 的共享提交/精确补丁，让各 owner 完成 M1；不是本文件宣称已完成这些修复。

## Progress / approval matrix

详细结论优先于早期审批日志：[S1-M1](integration-reviews/S1-M1.md)、[S2-M1](integration-reviews/S2-M1.md)、[S3-002](integration-reviews/S3-IR-002.md)。
历史索引：[integration-decisions.md](integration-decisions.md)。本轮最终审批提交：`6721ac8c3b9966bcb44ae5ef5595cad926433869`。

| 请求 | 已完成审批 | 尚未允许/尚待完成 |
| --- | --- | --- |
| S1-001 注册 | APPROVED，必须依赖修正后的 002 | 不准单独启用 Physics descriptors；无可应用共享 SHA |
| S1-002 事务 | NEEDS_CHANGE | 回滚数据/失败/revision/details 问题必须解决 |
| S1-003 target | NEEDS_CHANGE | 补 VFX 源闭包和失败 oracle；新目标未编译/运行 |
| S2-001 dispatch/注册/targets | APPROVED scope，生产注册依赖修正 002 | 用户选 shared-commit；没有供应 SHA；不得自行应用草案 |
| S2-002 publication | NEEDS_CHANGE | 限定三个动画类型/opt-in，通知去重及对称 teardown |
| S2-003 preview dependency | NEEDS_CHANGE | 新保存 kBuild 正确，legacy correction 插入点无效 |
| S3-001 | APPROVED 精确临时 glue；owner 报告已应用 | 不能进入领域 feature commit；公共行为验收仍属 owner |
| S3-002-A HUD | APPROVED 精确临时 glue，仅本地验证 | 原生 Simulate/switch/reload/lifetime 等未验证，不放行 M1 |
| S3-002-B 修订版 | APPROVED 精确临时 glue，仅本地验证 | 缺 Button 伪 foreground 负例；最终组合状态仍未测 |

### S3 approved patch bytes（目录 approved-glue；LF）

| 文件 | SHA256 |
| --- | --- |
| S3-IR-001.patch | 87dce0580d08f72083c86c2d2a5997b4fcaf36f79acc4b5bd75ea9a2b3cc07d4 |
| S3-IR-002-A.patch | 6e74f844f76d0f8900932c8d265987a0aeaf810228aa9e8353c2aa198c50ebfc |
| S3-IR-002-B.patch | 0b5302d55ce5950bf9386ac12d7686ed833cd3fb751ee7209f790b755a0743ab |

旧 B `ed834358...` 明确被拒，不能使用。S3 各请求选择 hashed temporary glue 路线，验证记 `validation_context=approved_glue`，应用前校验 hash/diff，交付时排除共享 hunks。
S1 偏好修正后一个协调共享 bundle；S2 用户明确选择 shared commit，不能擅自改为临时 patch 路线。

## Decision Log / concrete next implementation boundaries

1. **S1 事务优先**：当前 rollback 忽略 Undo 失败仍恢复旧 revision；RemoveComponent Undo 只重加默认值；EditorCommandResult 丢 structured details。
   旧坏质量 -1→修复为1→另一字段 final invalid 的失败事务会触发恢复被严格 writer 拒绝；非默认/disabled 组件 remove→Undo 也会丢值。
   需要完整可恢复组件状态、明确失败/partial-undo 状态及 rollback_failures/details 管线，不能放宽公开 writer 或假报原子恢复。精确要求/签名/测试在 S1 review。
2. **S1/S2 CMake 同步协调**：VfxAuthoringSmoke 自行编译 WriteService/Transaction/ContentService；RuntimeSmoke 继承源列表。
   新增 Physics/Animation hard reference 后，都要补对应领域 service 源。默认 build-debug 未必覆盖 EXCLUDE_FROM_ALL 的链接缺口。
3. **S2 publication**：ReloadAsset 先发 published 再调 reload callbacks，草案会双刷新。不可向所有 AssetEditor 广播重建，尤其不要破坏 S3 WidgetEditor working copy。
   仅三类动画或显式 opt-in；稳定 handle/发布 revision 去重，Open 重入/失败、Close、析构对称处理。patch 后 Asset 变 dirty，不能以 dirty 为由跳过必要的缓存指针刷新。
4. **S2 preview-only**：CollectDocument 在 AddHeaderReferences 之前执行。应在 AddHeaderReferences 对 Clip 匹配 PreviewMesh/build-input 的 header-origin edge 分类；
   不降级 Skeleton/SpriteFrames 等真实 runtime edge，不改其他类型、不重写历史文件。测 Collect 和 CollectDocumentReferences，再测 handler 新保存 header。
   原计划先独立实现/验证此修复，但用户要求交接，因此**尚未开始修改生产代码**。
5. **S3 brush**：Button 五状态是 UIControlVisual，只有 background；不是含 foreground 的 UIControlVisualOverride。修订 B 已纠正代码/正例；
   还须用不存在的 Button-state foreground + 独立未登记 GUID 做负例，避免静态 collector 收集反序列化根本不用的字段。与 S2 修改同一 Graph/Smoke 文件须协调组合验证。
6. S2 dispatch/CMake commit 依赖 domain 069a8c98，纯 S0 缺相应 header/source/test。可在基于 WIP 的单独 staging 分支形成 shared-only delta 并验证，供 S2 cherry-pick；
   不把 staging 当 S4 已合入或 M1 PASS。独立的通用修复则保持不依赖领域 WIP。

## Surprises & Discoveries

- baseline 已有 widget/vfx create；不重做 Widget 创建。recipe kinds 不扩，先创建资产再 asset_refs。
- PeripheralWorkspace 已参数化新计划，Editor 必须显式 --editor-user-dir + 私有 dock layout，New 使用实际 Empty startup scene。
- Editor 正常退出仍留 session；S0 runner 仅在自己进程 exit0、PID 消失且全身份匹配后归档清理。隐藏窗口用自己 PID 的 WM_CLOSE。
- 外部 AssetSystemStreaming Editor 曾占桌面/GPU；不 kill 其他任务，按 wrapper 等待资源。
- 线程 ID 仅作识别：S1 `01a240e7-1e80-7b00-ac96-0afe1b1c7ed5`，S2 `01a240e7-513f-7a72-ba8a-f90d04ccde36`，S3 `01a240e7-7018-72d1-82db-95641a2e7f4a`。
  本会话没有用跨聊天发送工具回发审批，Agent 通过审批文件读取。若使用跨聊天工具，按工具要求核对 human 授权；收到消息本身不等于反向发送授权。

## Validation / evidence

- S0：三树 Check/Configure/AHT/独立 smoke、Animation 16、Automation security/transport、3D 8组、Widget 76、Asset 67、GameUI smoke；代表性默认 Debug + 另两树 Editor、三树实际 MCP 均通过。
  原证据和失败修复见 progress.md；SDK/主配置/原 cache 哈希保护证据在 suite artifact root。没有人工视觉、Cook/Player E2E 的 S0 PASS 声称。
- S1 owner：2c913265 native-only/未注册；完整 Debug及6项回归记录于 native-physics 的 m1-buildminimal-20261204T2021387822、m1-tests-20261204T2023035043、m1-builddebug-20261204T2023299543/results.json。
- S2 owner：069a8c98 domain-only；Debug、16 animation / 31 security regression；新两个 target NOT_RUN。证据 `native-animation/m1/{delivery.json,domain-validation.json,build-debug-domain.log,baseline-final.log}`。
- S3 owner：代码仍未提交；native smoke 曾报98 checks、adapter已编译，公开首轮测试有失败并修正预期；**没有被 Integration 重新验证或 M1 放行**。
  001 provenance：`native-ui/approved-glue/S3-IR-001-provenance.json`；测试源 Test/NativeUIAuthoringAcceptance.py，实际最新报告读 S3 progress，不猜通过。
- 本轮 Integration：源码/API审查、精确 hash 和 git apply --check。没有应用共享生产 patch、没有新 C++ build/runtime；approval 是授权验证，不是执行结果。
- Integration 自有 integration-shared：New/Configure exit0，manifest ready；没有 exe、没有已启动 build/MCP。可继续用，不要误当预热已完成。

## Relevant Files / environment

计划根：`Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/`；先读 README、协议、contract、progress、本文件和必要 review，之后只读各自当前 M1/请求。
Suite：`F:\AiluEngine\Parallel\ai-native-gameplay-20261204\suite.json`，任务 manifests 在 tasks/，S0 冻结结果 s0-release.json。
统一证据：`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-native-gameplay-20261204\<task>`。
Integration 审查证据：`F:\AiluEngine\TestArtifacts\AI-Native-Gameplay\integration\s3-ir-review-20261204-01/02`。
源码/生成/index/build/bin/runtime/project/temp/NuGet/MCP 都按 manifest 隔离，SDK只读。工具管理 CMakePresets/CMakeUserPresets 不提交。

## Known Follow-ups / Outcomes

本轮审批已经结束并明确留痕，但所有领域 M1 实际验收仍未完成。不要继承历史 USER_SKIPPED 为通过。
未解决的共同代码修复、原生生命周期测试、组合 smoke/Editor/视觉及最终 S4 都交给接手者；未删工作树、未 push、未 merge master。
若新的 owner 更新到达，先合并其新事实与本快照差异；不能静默覆盖其未提交工作。

## Resume Protocol / first actions

1. 在 Integration 路径接任。先读 AGENTS、此文件及 review；核对 git status/HEAD、suite/task manifests 和各领域最新 progress/request。本文不是允许重放原始提案的授权。
2. 优先把 S1 rollback/typed restore/details 和 S2 scoped publication/collector 修正细化成可审查共享实现；确认 exact commit/hash 与领域依赖，保持 owner 路线。
3. 用现有 PeripheralWorkspace 的 integration-shared 做自己的源码/编译验证；需要 WIP staging 时显式记录 parent/context。不要写三个领域树代替 owner。
4. 通知/交接可执行 SHA/patch 和测试要求后，由领域 owner 自行应用、记录 provenance 并完成 M1。资源锁冲突等待，不结束其他任务进程。
5. 每个 milestone 必需检查真实通过后才进入下一阶段；逐分支合入后再做 S4 总回归、Cook/Player/E2E 和长期 architecture 提炼。

### 可复制的接任提示词

```text
你接任 AiluEngine AI Native Gameplay 的 Integration Agent。
工作目录 F:\AiluEngine\Worktrees\ai-native-gameplay-integration，分支 codex/ai-native-gameplay-integration。
先读 AGENTS.md 和 Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/HANDOFF.md，随后按其中链接读取全局契约、进度和当前 review/request。
S0 PASS；三个领域 M1 均未 PASS。保留 S3 未提交功能和 approved glue；不要重做领域实现或提前合并 WIP。
继续公共接口协调、共享修复/审批、代码审查，之后才做领域分支集成与最终 E2E。
先核对实际 HEAD/dirty/manifest/最新 owner 消息，按交接的 blocker 和交付路线推进，批量修改后最小充分验证，仅 build-debug。
不自动 push、清理工作树或覆盖主树其他任务修改。
```
