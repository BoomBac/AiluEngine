# S4-M2 · 跨模块真实游戏验收与交付

> Owner：Integration Agent。S4-M1 必须 PASS；不要用未合并分支或旧二进制进行最终验收。

## Purpose / Scope

证明三条领域能力同时存在时可共同工作、无共享接口回归、无需引擎源码修改即可生成和修复一个真实小型动作游戏。集成不是简单消除 Git 冲突；必须验证持久化、运行、UI、脚本、构建闭包、真实公开 Automation。

## Relevant Files

根 progress / contract.md / 领域 progress 与 integration requests；`Editor/Src/Automation/*`、`Engine/{Inc,Src}/Gameplay/GameplayRunSession.*`、共享 Component/serializer/asset/build/script/generated/CMake；`Doc/architecture/{content-authoring,e2e-game-acceptance,physics3d,game-ui,asset-system,reflection-codegen}.md`；现有 `E2EGameAcceptance`、`Test/RunE2EGameMcpSmoke.ps1`、`Test/GameUI*Smoke.cpp`、`Test/Physics3D*Smoke.cpp`、实际动画与 Automation smoke、BuildAssetGraph/Cook/Player smoke；现有 Capture/Frame validation skill。

## Implementation · Combat Sandbox：跨模块真实验收

### 1. Fixture 与独立 oracle（先锁定）

目标为小型第三人称动作游戏，不是完整商业项目。使用小型空项目、合法授权的带骨骼角色及 Idle/Run/Attack/Hit/Death clips（或使用已验证本地测试资产）；场景地板、墙体、台阶/障碍物、一个敌人和一个拾取/检查点，玩家可移动、攻击、受伤、胜负/结算与暂停。固定输入/参数/场景与预期独立版本管理；无可用动画素材是 blocker，不用静态替身声称骨骼动画验收。

建议 fixture 根（在 TestArtifacts 下，代码/小型清单可在 `Test/` 中管理；素材及生成产物不进 Git）：

```text
combat-sandbox/
  prompt.md                 # 给新 Agent 的固定自然语言需求
  source-assets.json        # 素材 URI/GUID、许可、源文件 hash
  authoring.json            # 真实资产与 scene recipe / transactions
  scripts/                  # Lua 玩法源码
  replay.json               # 固定步 action/hold 与 UI 交互 checkpoint
  acceptance.json           # 事先固定、独立于实现的 oracle
  defects.json              # 注入和恢复策略、期望失败证据
```

先锁定 oracle hash、step/range、容差、UI 目标分辨率、fixture 素材版本。阈值应由场景配置和期望行为推导，不以首次实现实测结果为真值。避免随机不受控与异步渲染假 determinism；seed 的真实覆盖按 S0。动态 Entity GUID 跨进程可能不同，使用稳定 authored IDs 或 semantic mapping 比较行为，不要求所有 hash 相同。

### 2. 冷启动 Agent 内容创作（真实公开接口）

启动一个只拥有游戏 project 和公开 API 使用指南（不修改 Engine checkout）的新 Agent，使用 `tools/list` / `automation.list_methods`、`reflection.get_type_schema` 获取能力。允许 Agent 编写 Lua、配置 project、调用既有 CLI/MCP；禁止为游戏新增 C++ 特例或直接改 `.alasset` 内部索引。验证可复用方法，而不是让测试 driver 调用内部 builder 代替 Agent。

创作顺序：

1. 导入/定位已有素材，创建地板/墙/敌人与玩家；自动拟合 Collider、绑定 Character Controller、配置层与 trigger。通过实际组件事务和预览读回。
2. 创建 `PlayerLocomotion` Controller/必要 BlendSpace，绑定真实 Skeleton Clip；Idle/Run/Attack/Hit/Death 和事件；Attack damage event 触发实际 gameplay hit query，不能仅按固定延时假装动画事件。Lua 只写游戏逻辑。
3. 创建 WidgetAsset HUD、PauseMenu、Result、可复用样式；HUD 显示生命值/击杀数，PauseMenu 真实 blocking 和 Resume/键盘输入；绑定 Scene HUD 和动态菜单依赖。
4. 运行 `gameplay.start/input/step/snapshot/assert/capture/stop`，结合 `physics.* / animation.* / ui.*` 最终实际方法；等待明确 UI layout/frame receipt，而非任意 sleep；保存、Stop、重新启动并回放。真实 Editor/GameView 画面应包含 HUD、角色及场景，不能只验证无黑屏。

### 3. 行为断言矩阵

| Domain | 必需 oracle（精确阈值在 fixture 事先锁定） |
| --- | --- |
| Physics | 角色可移动且墙阻挡/贴地/台阶条件正确，jump/落地事件，trigger/filter，攻击查询命中预期敌人；记录真实 pose/velocity/grounded/contact |
| Animation | Idle→Run→Idle、Attack 触发、真实攻击动画事件次数与 step window、Hit/Death 状态、blend 权重与状态合法；Sprite fixture 单独回归 |
| UI | 初始 HUD 值与角色数据一致，受伤/击杀后实时变化；Pause/Resume 真实点击或键盘路由，blocking 期间 gameplay 输入不推进角色移动（不是盲目要求整个 simulation pause）；目标分辨率布局无指定错误 |
| Cross | 一次 Attack 动画事件 → physics query hit → enemy health change → HUD/result 更新；每步 trace/receipt 可定位。非命中/错误 layer 不掉血，事件不可重复造成双重伤害 |
| Lifecycle | Stop/重新进入、Scene 切换、脚本/资产 reload、runtime 临时状态不回写 authored asset、stale handles 拒绝、无新的结构性 error/容量溢出 |

明确角色控制输入、动画参数、UI modal 的时间与线程关系，不依赖截图主观推断行为。每个 checkpoint 保留 `run_id`, `step`, actual vs expected、snapshot、event range、layout/frame revision、capture receipt。

### 4. 受控缺陷修复（核心验收）

每个缺陷单独注入、执行同一 replay，先证明 oracle 失败，再要求 Agent 使用结构化信息修复原资产/场景/脚本。缺陷可通过公开 transaction/Patch/脚本更新引入；不得改测试阈值/代码以绕过功能。一次只注入一个，恢复后再下一个。记录 method calls/diagnostic、before/after diff、真实证据。

| 缺陷 | 必需观察及修复路径 |
| --- | --- |
| 敌人与攻击层不匹配 | physics query/inspect 明确过滤原因；恢复 layer/mask 后 hit/health 断言通过 |
| 攻击 transition 条件错误（合法但不会满足） | animation runtime state/parameters/transition diagnostic；正确 patch 后事件和状态通过 |
| Attack 事件缺失 | event trace 与 fixture oracle 证明无事件；通过实际 Clip/Patch 或正确脚本绑定修复（不得改成无动画计时伤害） |
| 血条绑定错误 | UI snapshot + 真实 health telemetry，修复 Lua/元素引用；运行时实际 progress 对齐 |
| PauseMenu 按钮被拦截 | semantic hit-test/route 证据，调整 widget 层级/布局；真实点击触发 callback 并恢复输入 |
| 宽屏/小窗口布局越界 | `ui.validate_layout` 报具体元素/分辨率，Patch anchor/slot 后同一分辨率和正常目标均 PASS |

驱动可自动实施已知修复以验证接口，但最后至少一轮由冷启动 Agent 在不读取预设 good 值、不过度依赖实现源码的情况下完成故障定位和修复（oracle 只给需求及失败证据）；记录实际调用/失败次数/耗时，定性评价自主性。若 Agent 未能完成，如实 FAIL/记录能力缺口，不把人工修复冒充自主成功。

### 5. 新进程 / Cook / Player 验收

- 保存场景和新动画/UI/物理配置，关闭 Editor；独立新 Editor 进程加载同一项目，用相同 replay/acceptance，检查资源绑定/identity/序列化，防止同进程缓存掩盖问题。
- 使用实际 BuildPipeline/AiluBuild 与 profile（动态 Widget 额外资源按现有方式登记），验证 BuildAssetGraph/依赖报告、Cook `manifest_v1`（或当前正式格式）无缺失/错误类型。源 project 目录从独立 Player 的可访问运行根中隔离，不删除真实用户数据；用已 Cooked 包启动，不偷偷依赖原 Assets、Editor 或 MCP。
- 验证真实 Player 的最小动作：移动/攻击/血条/暂停和结算，尽可能复用 existing input/play smoke 与截图；Player 没有 Editor API，不强行要求 `gameplay.*` 可调用，使用已有 runtime harness/真实输入/日志和可观测 gameplay evidence。Editor 与 Player 的行为/视觉证据分开，使用对应实际 capture。原游戏 UI cooked smoke 回归。

### Validation / Acceptance Criteria (S4-M2)

- [x] 固定需求和 acceptance/oracle 已锁定，资产合法；新 Agent 使用公开接口独立生成场景与真实资产，未修改引擎源码/内部格式。 证据：C/oracle-lock-v1.json、License.txt、soldier-feasibility-01、game-authoring-02及ordinary-skinning-repaired-02。此项不包含其余行为/Player门禁。
- [x] Physics/Animation/UI 及 Cross/Lifecycle 断言均 PASS，所有事件与 UI frame/step receipt 对应，真实 capture 视觉验收通过。
- [x] 六类缺陷各有失败证据、诊断、原始内容修复 diff、相同 oracle 下通过证据；至少一轮冷启动 Agent 自主诊断修复成功。 Scoped evidence: C/fixed-remaining-and-defects-02、controlled-defects45-01、blind-agent-01/cold-repair-01。历史诊断FAIL和每批binary context分别保留；不表示其余S4门禁PASS。
- [x] 独立新进程 reload 回放及隔离 Cook/Player 实际运行通过；无隐含源资产/Editor 依赖，相关旧 2D E2E 和领域 regression 通过。
- [x] 最终 build-debug PASS；集成报告完整列出所有必需检查实际状态、artifact paths、版本、限制，不把 NOT_RUN 或 USER_SKIPPED 作为 PASS。

### Final accepted scope · 2026-12-06

**PASS_TASK_PRIVATE_PROVIDER**, evidence and limitations: [S4-M2 final report](integration-reviews/S4-M2.md) and
[capability matrix](capability-matrix.md). User-authorized isolated Jolt dfcf is the tested provider; original/default e77 remains unchanged and is not
certified by this result. All original numeric/geometry/velocity/height thresholds remain. Main game uses strict resource closure with shader
compatibility; actual official hidden Player03 is separate from static Verify and the legacy cooked-UI native harness. AI image review is complete
for the declared checkpoints; human manual/all-frame temporal/performance certification is not claimed. Reload acceptance covers initial100 only.
Authoring02 remains historically INCOMPLETE; later public repairs, final fresh/cold and actual delivery are independently recorded, not relabeled.
No default SDK promotion is required for or implied by this scoped experiment acceptance. The maintainer archival confirmation below remains pending.

## Outcomes / Documentation / Resume Protocol

由集成者更新长期 `Doc/architecture/`，区分当前真实实现与 future work；新增或更新领域 architecture entry、`content-authoring.md`/`e2e-game-acceptance.md` 中过时能力陈述。更新外部 Agent 快速使用指南（实际 methods/schema/示例、ownership/lifetime/threading/error、验证命令），不要复制所有源代码。

生成简短 Capability Matrix，每行一个实际功能，列 `Discover / Author / Inspect / Execute / Validate / Diagnose`，每格 `PASS / partial / unsupported / not_verified` 并链接验证证据；不是按接口数量打分。初始示例：

| Capability | Discover | Author | Inspect | Execute | Validate | Diagnose |
| --- | --- | --- | --- | --- | --- | --- |
| Physics3D body | — | — | — | — | — | — |
| Character Controller | — | — | — | — | — | — |
| Sprite Clip / Controller / BlendSpace | — | — | — | — | — | — |
| WidgetAsset / Style / Template | — | — | — | — | — | — |
| Game UI live input & layout | — | — | — | — | — | — |

`—` 初始代表未验证，不预填 PASS。记录 E2E agent 调用数/失败原因/时间（可选 token/人工介入数据如有）、baseline 差异、未支持能力与下一轮建议。所有 gate PASS 后根 progress 填写最终 SHA 和报告、维护者确认后移入 completed。Worktree 保留，清理必须获用户批准。恢复会话时读根 progress 与当前 milestone、各分支提交和 integration request 状态，不重跑所有已通过测试，除非代码或依赖变化使证据失效。
