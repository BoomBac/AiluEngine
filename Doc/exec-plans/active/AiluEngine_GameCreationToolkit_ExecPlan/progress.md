# Game Creation Toolkit · Progress

## Current Milestone

**M6 — Automated Playtest & Red/Green Repair · PASS（本轮停在 M6）**
M0 由用户明确 USER_SKIPPED；无待执行 M0 文件。M1 从现有工具/真实场景切入，不组织基准研究阶段。

## Progress

| Milestone | Status | Evidence / note |
|---|---|---|
| M0 | USER_SKIPPED | 2026-12-16 用户要求跳过 |
| M1 | PASS | acceptance-final-07 + prefab-01；全部必要 gate 通过，见最终记录 |
| M2 | PASS | iteration-06 + ScriptRegression16/16 + UI热更子集；最终证据见文末 |
| M3 | PASS | semantic-run-20261216-11 + 独立实图审查；最终证据见文末 |
| M4 | PASS | native-run05 + native-visual01 + final snapshot02 |
| M5 | PASS | ui-run08 + presets-run03 + WidgetEditor02 + 独立实图审查；见文末 |
| M6 | PASS | playtest-run-20261217-07 + 独立实图审查 + binary-snapshot-20261217-04；见文末 |
| M7 | PENDING | M6 PASS 后 |

M1–M6 已签收。历史失败及检查点保留，当前状态以文末为准。本轮停在 M6；M7 未读取或实施。

## Decision Log

- D01：M0 跳过；保留后续 milestone 的小规模实际计量，不声称已优于网页。
- D02：Python 标准库薄 SDK 与 CLI 优先，复用既有 MCP / Automation；不向 Engine 引入新语言依赖。
- D03：所有持久化内容采取现有 owner 和事务/资产 revision 契约；高层编译器不直接修改权威 JSON。
- D04：Lua + Prefab + WidgetAsset 优先承载 Gameplay Kit；只按真实案例提取少量模块。
- D05：最终原创热气球经营原型作为跨域 E2E；不复刻现有商业游戏，先以基础几何和现有合法资产构建。
- D06：命名/路径是建议落点，先核对实际 checkout；复用已有正确实现，不重写。

## Surprises & Discoveries

- 原始 GameRecipe 已有 64 assets / 256 entities 限额。不能仅为生成效率解除限制。
- 现有 LuaLS、typed asset ref、脚本/Widget 热重载及真实 MCP 测试可复用。
- 既有内置游戏模板为 Gameplay Kit 提供真实抽取对象。
- 现有 Physics3D 验收存在 provider 限定；当前任务不改动默认 SDK。

## Validation

每次 milestone 实施后追加：
- source commit / checkout / binary / fixture / 环境
- command、预期与实际、PASS/FAIL/NOT_RUN/NA
- RPC 数 / 用时（若同条件可测）、冷/热条件
- 真实持久化、断言、日志、capture、Cook/Player 证据路径
- 问题、原因、修复、复测；不放宽失败 oracle

## Blockers

当前 M3 无未解除阻塞。历史失败、资源等待和 NOT_RUN 检查点保留在下方，均不代表最终状态。

## Next Step

M3 已完成并停止在本阶段；等待用户指定下一阶段。恢复时先核对分支、提交及工作树，再只加载获准 milestone。

## Outcomes / Known Follow-ups

已交付标准库 SDK/CLI、Lua 迭代、派生语义目录、真实原生预览和事务布局，以及保存重开验收。网页 A/B 未执行，shader 参数编辑与成品美术不属于本次交付。

## Resume Protocol

保留本文件既有历史，追加决策、检查点和 evidence。更新 Current Milestone 时必须附上一阶段的明确 PASS。若暂停时阶段未完，保持当前阶段、记录正在处理的文件、失败命令、阻塞与下一条可执行步骤。禁止以文档生成代替测试。

## 2026-12-16 M1 implementation checkpoint

- Baseline：`67012413`；branch：`codex/game-creation-m1`；checkout：`C:/Users/liusongchen_e/.codex/worktrees/game-creation-m1/AiluEngine`。原主工作区未修改。
- 最小入口：抽取既有 Python MCP 测试 client 成共享标准库 transport；原 NativeUIUsabilityAcceptance 通过 adapter 复用。SDK/CLI 放在 `Tools/GameCreation/`，无 Engine AI/Python 依赖。
- SDK：同 session 长连接、默认只读、显式 host grant、typed exact URI、revision-bound transaction plan、现有 Recipe、save/capture；保留 64/256 上限，不自动跨块提交。
- D07：客户端预查无法防止切换到同 revision 的其他 Scene。最小补齐 Editor transaction/recipe/save 的 optional `expected_scene_guid`，与 revision 在现有主线程 owner 校验；旧调用兼容。
- D08：CLI apply 必须传入审查时的 `--scene-guid` / `--expected-scene-revision`，不自动采用新的 revision。
- D09：按用户授权在 M1 内并行划分 transport、SDK、Editor guard、隔离构建、真实验收；无跨 milestone 实施。
- 冷 Agent 只读取 Toolkit README 与 garden 示例，交付 `examples/cold_courtyard.py`（110 对象及明确 GUID 的 Adjust）；其运行结果尚待真实 Editor 验证。
- 静态/模拟协议：transport 5/5、SDK 5/5、CLI 5/5 初次通过；不等同真实 Automation/场景/图像验收。最后统一测试结果待追加。
- MCP offline Debug 构建 PASS：`F:/AiluEngine/TestArtifacts/game-creation-toolkit/m1/build-20261216-01/artifacts/mcp/AiluMcpServer.dll`。
- 隔离 Debug 配置曾因 Jolt 快照缺 `.git` 的 pinned clean 检查失败；从本机对象库建立同 pinned revision 独立 checkout 后配置成功。未更换 provider，保留首次失败日志。
- 当前完整 `cmake --build --preset build-debug` 运行中；日志 `F:/AiluEngine/TestArtifacts/game-creation-toolkit/m1/build-20261216-01/logs/build-debug.log`。
- 真实运行：NOT_RUN（等待含 GUID guard 的本任务二进制）；PNG 传输、图像分析、现场视觉分别保持 NOT_RUN；不得进入 M2。

下一步：完成本任务 Debug 构建，使用现有 Desktop 资源锁运行私有 Empty 场景创建/修改/冲突/回滚/save/restart/capture；审查真实证据后逐项填写 M1 gate。

### M1 real-run checkpoint (not accepted)

- 完整 Debug 构建及安全修复后的增量 Debug 均 PASS；最终版本仍需包含下述 Undo 修复后再验收。
- 标准库测试：20/20 PASS，`F:/AiluEngine/TestArtifacts/game-creation-toolkit/m1/final-python-tests-02.txt`。
  其中新增同 revision 成功/no-change 的 plan 防重放测试；transport 故障注入前先完成正常 initialize，故障 oracle 保持 2 秒超时/截断/错误 ID 不变。
- `acceptance-baseline-01/report.json`：FAIL。真实 host 权限/本地只读与 preview 成功，但旧 Editor 无 StaticMesh descriptor，apply 报 `invalid_type`。
- 已补静态 Mesh typed descriptor，网格/材质加载在 owning 副本中 staging，发布回调后重检原 Scene lifetime、GUID、revision、结构、entity generation/pointer，再提交。
  Undo 保留原 Ref；替换 Mesh 保留已有材料槽，仅初始双空时采用原放置 owner 的默认材料。此补齐未向 Engine 引入 AI/Python。
- `acceptance-final-01/report.json`：FAIL。新 Editor 的 CLI、权限、跨项目、110 对象 preview/apply 已执行；Undo 报
  `command_failed: could not restore the original parent, sibling position and local transform`。已停止后续写入，未将创建成功当作阶段 PASS。
- Surprises：事务逆序 Undo 使用正常 deferred deletion；已撤销创建但尚未真正删除的节点仍影响旧 sibling 位置恢复。正在修复原 owner，不能提前销毁 GPU 资源或冲刷无关 pending delete。
- MeshPlacementAutomationSmoke 目标初次链接缺 ComponentEditorHelpers，已补最小 source closure 后构建 PASS；其旧任务 artifact root guard 正在适配合法的新任务 fresh 子目录。
  smoke 运行尚 NOT_RUN，不将目标编译通过记成测试通过。
- 层级契约已澄清：Spawn 先 parent 后设置父级局部 transform；冷示例仅在本场景无旋转父级的前提下进行显式 world-to-local 换算。
  第一次冷生成后的文档澄清/修正是实际迭代，不声称零修正生成。

当前 Next Step：修复 deferred deletion 与事务 Undo 的 sibling 恢复冲突、统一增量编译，使用新 artifact run 重测全部 M1 必需 gate。
M1 保持 IN_PROGRESS；M2–M7 未读取/未实施。完整重开/引用/rollback/PNG/视觉仍不得签收。

### M1 verification checkpoint — remaining material/capture gate

- Undo 修复后完整 Debug / 增量与 MeshPlacementAutomationSmoke 构建 PASS；smoke-01 实际 72 checks PASS（hidden graphics，未声称视觉通过）。
- `automation-security-01`：既有 `Test.exe --automation-security-tests` 31/31 PASS，exit 0。必要 target 生产源闭包已补齐；先前链接失败及一次活动二进制复制争用日志保留。
- `acceptance-final-02`：FAIL，新增的 shader `_AlbedoValue` 编辑请求被现有 asset.set_property 的 object schema 拒绝。核实当前 GenericReflectionAdapter 没有公开 shader 参数路径。
  M1 的材质替换仍严格验证 GUID/绑定/持久化；fixture 改用现有 `engine://Materials/MAT_Red.alasset`，shader 参数编辑记 UNSUPPORTED / follow-up，不将原颜色请求标 PASS。
- `acceptance-final-03`：FAIL，harness 在 exact recipe replay 后复用旧 revision，SDK 正确拒绝。测试显式重新观察已完成 replay 的新状态再测试 recipe_conflict；错误码、内容 hash/GUID 不变 oracle 保持。
- `acceptance-final-04`：内容、Undo/Redo、错误/typed ref/组件/回滚、Recipe 创建/重放/冲突、CLI、保存重开及 PNG 传输 PASS；独立视觉 FAIL，PNG 近黑。
  `visual-review.json` / `acceptance-evaluation.json` 保留整体未通过；不是 PNG 存在即签收。冷示例已按公开 schema 改为 explicit directional kLux 50000 与 point kLumen 800，待新图验证。
- 已补事务 owner 原生失败 diagnostics：实际 failed_operation_index / operation / failed_stage / property_path / temporary_id，不从 rollback 猜测；相关 Debug 编译 PASS。
- `acceptance-final-05`：FAIL，64 对象比较之后首次 cube _mesh_guid setter command_failed，原生 index=5、state_restored=true。未重放写入。
  当前在核实默认材质 weak reference 被回收后的恢复：通过 AssetSystem 取得同一已注册 M_Default；不强制示例传材料绕过默认路径，也不放松 ready/type/bounds 校验。
- 同一次 final05 的等量 64 bare entities create+position+cleanup：原 RPC 258 tools/call / 6.447s / helper 9 行，SDK 7 tools/call / 0.474s / helper 7 行。
  单次、固定 raw→SDK 顺序、含连接和清理；非稳定 Benchmark/完整 110 对象 raw 对比，整体 run 仍 FAIL。所有 JSONL 原始 trace 保留。
- 曾遇非任务 Editor PID 42148，占用时拒绝运行且未关闭它；其退出后才按现有 Desktop 独占锁恢复。

Current blocker：默认材料生命周期检查及修复后的真实可见 PNG。下一步：完成默认路径最小修复和增量构建，在相同 64 对象较长前置流程下重新跑 M1；图像需人工/模型实际查看。
M1 仍未 PASS，M2–M7 未进入。

## M1 final outcome — PASS (2026-12-16)

本节为当前最终状态，优先于以上历史检查点。用户跳过 M0 的决定保持不变；没有网页 A/B、全仓审计或 M2 实施。

### Delivered

- `Tools/GameCreation/README.md` 是唯一短入口；标准库 SDK/CLI、共用 MCP transport、garden / cold_courtyard 示例与可复现验收 runner 已交付。
- 场景创建/变更通过原有事务；资产/Recipe/Prefab/保存/捕获通过原 owner。未新增 Engine AI/Python 依赖或资产格式，未直接改写权威场景/资产 JSON。
- 已补实际暴露的 owner 缺口：原子 GUID/revision guard、静态 Mesh typed 字段与资源快照、加载回调后重检、延迟删除下的 hierarchy Undo、精确失败 diagnostics。
- 256 计划实体预算包含所有 Prefab 成员，跨实例重复 GUID 在 lookup 前拒绝；Recipe 保留 64 assets / 256 entities。显式材料先绑定，默认材料通过既有 AssetSystem 恢复。

### Final validation

| 层级 | 结果 | 命令 / 证据 |
| --- | --- | --- |
| 源码与边界 | PASS | scoped diff review；git diff --check；无 generated 手工改动 |
| 标准库协议/SDK/CLI | PASS 23/23 | python -B -m unittest discover -s Tools/GameCreation/tests -p test_*.py -v；final-python-tests-04.txt |
| Debug 编译与链接 | PASS | cmake --build --preset build-debug；最后 material 增量 build-debug-material.log；原 preset 已恢复 |
| 既有 Automation | PASS 31/31 | 当前 Test target；--automation-security-tests；automation-security-02/stdout.log + exit.json |
| 既有 Mesh placement / hierarchy | PASS 72/72 | 当前 smoke；Desktop lock；smoke-02/run/report.json |
| SDK/CLI、Recipe、拒绝与 rollback | PASS | acceptance-final-07/report.json / trace / CLI JSON；失败索引与恢复状态均断言 |
| 110 对象创建/调整/Undo/Redo | PASS | cold_courtyard；GUID 收据，无手工唯一 GUID 查找；无关对象 fixture 保留 |
| 保存、新 Editor 进程重开 | PASS | 全部 110 GUID、父子/世界和局部 transform、Mesh/Material/Script 引用一致 |
| Prefab helper 原生验收 | PASS | prefab-01/report.json；正常 asset.create、published_revision、stale conflict、实例化、Undo/Redo、保存重开，seed 保留 |
| PNG transport | PASS | camera capture request/status/read；garden.png 960×540，frame 415，scene revision 270 |
| 图像数值 | PASS（记录） | capture-analysis.json；mean luma 53.02/255、P95 180.53；不据此单独判视觉 |
| 实际视觉 | PASS（M1 几何范围） | 主/验收 Agent 分别打开 PNG，桌椅/路径灯/树可辨、父子形状正确；visual-review.json |
| 成品美术 / 原生键鼠手工编辑 / Cook / Player | NA | 不属于 M1 必要 gate；没有将它们标为 PASS |

证据根：`F:/AiluEngine/TestArtifacts/game-creation-toolkit/m1/`。
主场景：`acceptance-final-07/`；Prefab：`prefab-01/`；最终聚合：`acceptance-summary-final.json`。
二进制：`build-20261216-01/artifacts/`。最新 Editor SHA256 `074114407599e2d8f404227d1e34ac83c640bf28679e5e3a621ceb18702e5f03`；
Engine `9e4680ed4060952cd392015b06b0d868331bf79303f0cf929d3249e7c37b310f`；MCP `3125ddd2dee1e1873963705dbeb327295a5ecd5ad5c7ec8a2b24d278714f7e9c`；
Test `d000c64ea55f243e028ec62cd016e4bfe3567d7377e64ce2d4f04479a3e07f7a`。
完整 session、source.diff、tool-source-hashes、原生错误、PNG 与 binary hashes 均在相应 run 内。工作树由本会话关联；主工作区未由本任务改动。

### Efficiency and limitations

同机单次 64 裸实体创建+position+清理：raw 258 tools/call / 6.5167s / helper 9行，SDK 7 tools/call / 0.4511s / helper 7行。
口径含连接/发现/清理，固定 raw→SDK 顺序；raw 每项 Undo 与 SDK 单历史项 Undo 的粒度不同。没有稳定加速比或完整110对象 raw 对比结论。
性能笔记：`Doc/performance/2026/2026-12-16-game-creation-sdk.md`，含问题、机制、原理/取舍、真实对比、失败与局限。

- 冷 Agent 首稿经过局部坐标与物理灯光单位的公开契约澄清，未声称一稿无修正；短 README/示例已同步。
- 默认棋盘、过曝顶面、无地面/地影仍是可见局限，仅签收几何可见性；材质 GUID/持久化通过不等同红材质的视觉品质通过。
- Shader 参数编辑是现有能力缺口，记录 UNSUPPORTED；未靠放宽原 API schema 或预期蒙混，材质替换使用合法已注册资产。
- 代表手工内容的无关对象 fixture 经正常 owner 创建并保留；没有声称执行过前台原生键鼠编辑。
- 所有失败 run（baseline、final01–05，含 final04 独立视觉失败）和链接/环境失败日志保留。NOT_RUN/FAIL 没有被追记为原 run PASS。

### Resume

M1 已 PASS。后续可从 M2 开始；只加载 README、progress 与下一当前 milestone。本次没有打开 M2 文件。
私有构建复现：`build-20261216-01/reproduce-build.ps1`，环境 bridge 仅运行时暂存，finally 恢复；原 CMakePresets 与用户主 cache/provider 未被替换。

## M2 implementation checkpoint (2026-12-16)

- 用户明确授权在同一独立工作树继续 M2。baseline/source commit `876cbad0`，branch `codex/game-creation-m1`；M1 PASS 不变。
- Current scope：只读 README、progress、m2-lua-iteration；不读 M3，不网页 A/B，不全仓审计。M2 产物根 `F:/AiluEngine/TestArtifacts/game-creation-toolkit/m2/`。
- 最小入口已核实：asset.write_script 的 compile-only/expected_hash/原子替换和 ScriptSystem 队列、prototype、on_reload、callback epoch/UI 清理。
- 分工：Engine ScriptSystem 与 ScriptRegression；Editor script.validate/status 与严格写；Python SDK/CLI；私有真实验收；集中构建/NoLua。均局限当前 M2。
- SDK 新方法 `Game.ScriptUpdate(uri,source,expected_hash)` / `ScriptValidate(uri,source=None)` / `ScriptStatus(uri)`；更新只调用一次现有 write_script，强制 validate=true，不自动读新 hash 再覆盖。
  保留原错误 details，不将保存/queued 解释为 ready/首帧。CLI 增加 script-update/validate/status，validate valid=false 退出1；M2 SDK 4项、CLI 8项本地请求契约测试初次 PASS，尚不等同真实 Lua 验收。
- Editor 新接口 readonly；write receipt 扁平合并 saved/compiled/source/active/status 等字段。源上限沿既有4MiB，项目 contained source、资产身份/revision 与写前 hash 再检查。
  Windows ReplaceFileW 不提供对任意非协作外部 rename 的路径级 CAS，不能夸大保证；保留该系统限制。严格带 expected_hash 请求强制编译，legacy 无 hash validate=false 保留兼容。
- D10：状态迁移仅 `self.state` opt-in，无 metatable 的一层 string-key→bool/finite number/string，条目/字符串有预算；无 state 不迁移。
  不复制任意 closure/userdata/thread/C++引用，沿新 instance + properties 注入；on_reload 重建 handles/订阅。复杂 state 报 restart_required，不新增通用迁移框架。
- D11：共享 require 优先采用保守 restart_required；必须记录实际已解析 project-local 依赖，并在显式 task-run 重启安全点仅失效已知 package.loaded 条目，不 reset 全 VM。
  模块 pending restart 时无关脚本不得被自动重建；普通简单脚本必须真实同 run 更新成功。实际实现/限制待测试确认。
- 重复 tool+watcher 通知必须由 source/active hash 去重，不能让同一保存无故重复 generation/on_reload；待 Engine 实现验证。
- M1 已验收核心 binaries 30文件已复制/逐 hash 核对至 `m1/binary-snapshot-876cbad0/`，保留旧证据。仅复用同任务私有 build cache，不改主 build/cache/provider。
- M2 构建脚本 `m2/build-m2.ps1` 已准备，尚未运行；等待源码完整后一次 build-debug + ScriptRegression + GameUINoLuaCompile + Physics3DNoLuaCompile。
  NoLua 后者包含 ScriptSystem.cpp 并过滤 Lua/sol include；最终新二进制 snapshot 在 M2 根，资源仍来自独立 worktree，需记录资源 hashes。
- LuaLS/HeadTool 正式生成、NativeUI 热重载回归与真实移动/HUD/capture、时延样本均尚 NOT_RUN。没有把 NOT_RUN 标为 PASS。

M2 Next Step：完成 Engine 窄状态 DTO/安全 reload 与 module policy，核对 Editor 合同后集中构建，按 m2 Acceptance Criteria 执行私有真实验收；保留每次失败和下一条可执行步骤。
### M2 review/build checkpoint

- 30/30 Python 契约通过（m2/unit-tests-02.txt）；update 必须显式传同次审查的 GUID/hash，禁止 URI 重建后误覆盖。
- run01 Debug FAIL：Editor AssetTypeName 重载/AssetStorage incomplete，已修 CPP 类型与 include。
- run02 默认 Debug PASS、ScriptRegression target 缺 ScriptEntity include FAIL；run03 主 Debug 与 ScriptRegression 14/14 PASS，NoLua 缺 Entity/Scene/Declarations include FAIL。
  已补直接依赖，不删 NoLua 覆盖、不启用 Sol/PCH。run04 默认 Debug、ScriptRegression、两个 NoLua target 全 PASS；失败日志按原 run 保留。
- 独立 review 已修：raw CRLF/无尾换行 hash、实际 stock searcher 路径、多返回、候选依赖替换、反向线性可达、整数保真、安全点故障清理和直接全局写分类。
- D12：ScriptSystem fault/清理；可信 caller 在诊断后显式 gameplay.stop(cancel:true) 再修复重启，不声称自动停 run 或任意副作用回滚。
  manual run 必须显式 step 推进队列；status 查询不暗中 step，验收记录真实步数/checkpoint。
- HeadTool 正常生成已有 gameplay.has_event_sink/emit_event 的 LuaLS 声明，无手改 generated / 虚构 API。
- M2 snapshot 已复制24文件并校验：m2/binary-snapshot-20261216-01；Editor BF74945335B1ABB3982DA8DED311BA316E2A5AFBC89C3D369AA4E6F44008E035，
  Engine BCCAABDD9BDE5FF225A538C1FFF86F96F38B82DEA6B6B3E270D7773260B94182。正式 snapshot 的 ScriptRegression 14/14 PASS（script-regression-02）。
- 性能笔记 Doc/performance/2026/2026-12-16-lua-file-iteration.md 已记录机制/取舍/证据，真实时延仍 NOT_RUN。
- 外部 Editor/构建存在时只并行隔离 CPU 构建，不关闭其进程；真实 GPU/Desktop 验收必须遵守既有独占锁。

M2 当前尚未签收。下一步：对新 snapshot 执行真实 Editor 好→坏→好、多实例/模块/故障清理和 NativeUI hot-reload 回归。

### M2 background-only steering (2026-12-16)

- 用户明确要求 Editor 验收后台启动；此约束适用于剩余 M2 验收和相关 NativeUI 子集。
- iteration-01 FAIL：owned overlay 阻挡真实 HUD hit test；通过正常 show(false) 的隐藏 owned popup fixture修正，保留原 click oracle，不 force 输入。
- iteration-02 为前台排错尝试，tool 好坏校验/双实例等已执行，但 direct disk watcher 长期 pending；该轮不作为最终后台验收证据。
  新 driver 删除 NativeInput/Foreground/Restore，固定 SW_HIDE + CreateNoWindow + MCP，新增只读 HWND/IsWindowVisible/前台 PID 审计。
- 根因已定位：EditorApp 原 WatchDirectory 只在 OnGetFocus 执行，后台编辑没有后续分发。修复复用 FileWatchService.PollFiles 与原 dispatcher，
  before_update 用 steady-clock 250ms 节流，只轮询 ScriptSystem.GetTrackedSourceFiles（已加载 source/已知模块），不做周期全 assets/shaders 递归扫描。
- PollFiles 与全量 watcher 共用已知基线，仅更新本次路径；首次 Added、修改、删除/重建正常派发，原 OnGetFocus 全量流程保留。
  ScriptRegression 新增 Tracked File Polling group 验 subset 不吞其他文件事件。Getter 在 NoLua 返回空；删除源标失败保留旧prototype，已知模块删除要求重启。
- 当前在 run05 集中编译 default Debug、ScriptRegression（目标15组）和两个 NoLua targets。成功后复制新 snapshot02，不覆盖 iteration01/02 所用 snapshot01。

M2 仍未 PASS；下一步新二进制全后台 iteration03，好→坏→好、共享模块、初始化故障停机、清理、capture 和时延全部按原预期重新验证。

### M2 final-review checkpoint

- run05 Debug、ScriptRegression 15/15 与两个 NoLua 编译 PASS；Python final suite 已增至32/32（unit-tests-04.txt）。
- iteration03 FAIL：隐藏/非前台审计通过；UI旧layout revision被拒绝，未应用输入。driver只对该无副作用冲突有界重观察重试，保留revision校验。
- iteration04 FAIL：已通过同run热更、坏源watcher修复、模块重启，旧句柄ui.inspect返回明确invalid_handle而非空列表；driver按真实契约验证不可用，保留旧错误。
- iteration05（snapshot02）后台全流程 PASS、exit0，4次审计窗口均隐藏/前台PID不是任务Editor；含init fault caller-stop/cleanup/recovery及CLI。
  该轮仍是最终复核修复前的诊断证据，不能替代最终snapshot03验收。validation44.5ms/apply100.2ms/adoption482.9ms/observation436.1ms，总1.064s；含手动step/轮询，非纯Lua编译时延。
- 末次限定复核发现并修复：full watcher rename只通知新路径导致旧路径移除漏报；现在旧.lua同入口通知，新增真实rename→poll→dispatcher→ScriptSystem回归。
  source恢复失败原只有文字错误，现在返回state_restored/rollback_failures/身份/hash/recovery，SDK按既有策略锁后续写、保留只读。
  非协作外部改写叠加Save失败的native竞态注入尚NOT_RUN；已有源码链路复核和SDK失败详情回归，不虚构该并发场景实测。
- 既有GameUIRuntimeSmoke窄热更模式补本任务产物前缀和缺失直接includes/Camera限定名；编译失败记录保留，不删除断言或换Lua开关。

当前M2仍IN_PROGRESS：等待run06最终Debug/NoLua/16组回归、snapshot03后台全流程及既有UI生命周期子集，再检查图像与聚合进度。M3未读取/未进入。
## M2 final outcome — PASS (2026-12-16)

本节为M2最终状态，优先于上面的历史检查点。M0保持USER_SKIPPED、M1保持PASS。只完成M2，不进入或加载M3。
同一独立worktree `C:/Users/liusongchen_e/.codex/worktrees/game-creation-m1/AiluEngine`，branch `codex/game-creation-m1`，基线 `876cbad0`。

### Delivered and boundaries

- SDK/CLI的ScriptUpdate/Validate/Status复用现有Automation；更新需显式expected GUID/hash、destructive权限；只编译校验不执行chunk。
- source/active原始字节hash、generation、adopted/observed/failed计数与定位诊断可查询；不把saved/compiled/queued当新代码首帧。
- 普通逻辑同run重建+显式有界self.state迁移，双实例不串；实际文件searcher依赖记录，已知模块保守restart_required，显式重启本task后选择性package.loaded失效。
- 后台250ms追踪文件轮询复用旧watcher/dispatcher；不抢焦点，不递归扫描全项目。rename同时通知旧Lua路径。
- fault安全点清理epoch/订阅/ownedUI；可信caller显式gameplay.stop(cancel:true)，保留diagnostics后修复重启。没有声称自动停run或任意副作用回滚。
- GUID/revision/源CAS/资产Save边界保留；不完整源恢复返回结构化state_restored/rollback_failures使SDK锁后续写。
- LuaLS经正式HeadTool生成，补已有gameplay telemetry声明；无Engine AI/Python依赖、资产格式变更或手工generated修改。

### Final validation

| 层级 | 结果 | 最终证据（相对M2产物根） |
| --- | --- | --- |
| SDK/CLI协议 | PASS 32/32 | unit-tests-04.txt；含CRLF/无尾换行、严格GUID/hash与恢复不完整锁写 |
| Debug编译/链接 | PASS | build-20261216-06/logs/{build-debug,build-targets,build-complete}；原preset已恢复 |
| 原生ScriptRegression | PASS 16/16 | script-regression-04/{stdout.log,stderr.log,exit.json}；含真实rename旧路径失效 |
| 受影响NoLua | PASS（编译） | GameUINoLuaCompile + Physics3DNoLuaCompile，后者含ScriptSystem.cpp、无Sol/PCH；不声称完整NoLua Editor运行 |
| 现有UI热更生命周期子集 | PASS | ui-hot-reload-01/audit.json + run/m3-script-report.json；借用HUD保留、owned widgets/list/tween/复制delegate/router epoch清理 |
| 最终真实Editor/MCP/CLI | PASS | iteration-06/report.json + trace + CLI JSON；进程exit0，单Editor全流程 |
| 后台约束 | PASS（观测范围） | iteration06四次SW_HIDE HWND审计；UI smoke 1313次20ms采样，visible/foreground-owned=0；非连续形式证明 |
| PNG transport | PASS | iteration-06/v2.png，960×540，capture前后run_instance/step不变 |
| 图像数值 | PASS（记录） | capture-analysis.json；mean luma73.07/255、P95 170.13；不据此单独判视觉 |
| 实际视觉 | PASS（M2范围） | 主/验收Agent分别查看PNG；蓝色约75%速度条与两cube可辨，visual-review.json |
| 完整NativeUI前台键鼠/成品美术/Cook/Player | NA | 本阶段未执行，也未标PASS |

UI smoke的 `--m3-script-only` 是已有测试的历史模式名，与本计划M3无关；没有运行NativeUIUsabilityAcceptance的前台键鼠全套。
这里只验相关热更生命周期子集，其余内容不冒充已通过。

最终二进制快照 `binary-snapshot-20261216-03`，实际复制并校验，不覆盖旧快照；UI smoke依赖Engine相同。
Editor SHA256 `1CCB27EABAA6FE92B52A0E675DD349A7743542D47831725DEB265C478529D7BC`；
Engine `B36B55F1E991FFB35113B0B235DF781C86153B8BD1304C46D6F42E0B7C2E7AE7`；
ScriptRegression `BBFA27E5A4D843B47F81C4396B47D294FCDCE78E464E318CE4AA02F38218D776`；
UI smoke `5ED3565BEDF8D2010C656E4D17538CE0F647E8C6313F74F34D977610459F1DB4`。
MCP沿用M1已验快照，SHA256 `3125DDD2DEE1E1873963705DBEB327295A5ECD5AD5C7EC8A2B24D278714F7E9C`。
资源仍从独立worktree加载，二进制复制不等于资源冻结；最终source/resource哈希与patch另存M2产物根。

### Acceptance and latency

- 同run v1→v2：generation1→2、source_hash=active_hash=3156169ee92f0d10、2 adopted/2 observed；MoverA x从0.5→2.049999，速度反馈0.25→0.75，run_instance保持。
  两实例ticks差105贯穿迁移；旧版回调不再增加，fresh owned popup替换，borrowed HUD保留。
- tool语法错误保留旧源/active；stale hash和错误GUID拒绝且不重放；磁盘坏源保留、status失败而旧prototype继续，真实watcher修复至v3。
- 共享模块的两consumer restart_required，无关脚本generation/create不变；显式task stop/start后模块新速度可观察，Editor不重启。
- 初始化副作用事件后抛错，status含M2_INIT_FAILURE、faulted计数、restart_required；caller停run后旧UI句柄明确invalid_handle，authoring位置恢复，再修复重启通过。
- 最终实际样本：validation23.76ms、apply45.01ms、adoption322.77ms、first observation351.66ms、total743.19ms。
  最后包含30个manual steps/遥测轮询；不是纯Lua执行时间、自动模式保证或稳定Benchmark。另一次诊断PASS样本1.064s保留，不做加速归因。

证据根：`F:/AiluEngine/TestArtifacts/game-creation-toolkit/m2/`；聚合 `acceptance-summary-final.json`。
性能工程笔记：`Doc/performance/2026/2026-12-16-lua-file-iteration.md`，含问题/原因/机制/原理/取舍、两次真实样本与未测局限。

### Limitations / retained failures / resume

Windows不提供任意非协作rename下的路径级CAS；timestamp polling可漏相同mtime编辑。复杂state、schema与模块使用明确重启策略；嵌套/native副作用不保证事务回滚。
非协作改写叠加Save失败的native并发注入NOT_RUN，仅源码恢复链路和SDK结构化锁写回归通过。未测大规模路径frame-p95、长期稳定性或网页A/B。
图像中棋盘材料、无地面、按钮文字不可辨仍为局限；仅签收本阶段HUD反馈与几何可见性。
所有build01/02/03、GameUI build01/02和iteration01–04失败保留原结果；iteration02含早期前台排错，不作为最终后台证据。
没有把NOT_RUN/FAIL追记为原run PASS；未关闭其他用户进程。

下一步仅在用户继续要求后加载M3；本次停在M2 PASS。当前milestone文件的Acceptance Criteria全部有上述真实证据，主工作区不由本任务修改。
## M3 implementation checkpoint (2026-12-16)

- 用户在同一独立worktree授权继续M3，baseline57c03709；工作树开始clean，M2 snapshot03逐文件校验保留。
- 已读README/progress/当前m3，Architecture index及相关AssetSystem/content；未读M4。继续用户要求的全后台Editor验收。
- 复用AssetSystem/AssetEditor、Automation registry、M1事务/Prefab。旧warm_living_room脚本中的asset.import/get_bounds/raycast在当前registry不存在，不能假装已有工具可用。
- 派生JSON目录+独立labels、stable query pagination、metadata proof/CPU bounds、指定ground三角形raycast、M1布局便利层、有界真实asset preview正在接线。
  不增第二资产库、不写Catalog、不在Engine引入AI/Python。不确定metadata或snapshot/source匹配保持unknown，Prefab无可信bounds则明确拒绝自动布局。
- 本地定向资源检查不足30语义样本；用户曾授权官方CC0下载，随后明确暂停并自行准备。已停止网络：仅保存官方furniture页面，download-link返回forbidden，未下载ZIP。
  当前等待用户资源目录/ZIP；不得用30虚拟记录替代许可素材AC。API smoke-only显式不满足完整语义gate。
- 产物根F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3。私有集中build脚本/三项CPU最小回归fixture已准备，尚未构建M3。
- 根负责SDK/CLI接线、预览与HTML contact sheet及最终记录；阶段内并行实现catalog、layout、native metadata/raycast、preview、验收、build。

下一步：完成source/snapshot proof与合法mesh导入/move owner薄接口，一批构建后跑后台API smoke；用户素材到位后完成30样本真实park/room、刷新、持久化与缩略图/场景实审。当前所有native/完整M3 gate均未PASS，不进入M4。
### M3 proof/build checkpoint

- SDK/CLI、catalog、layout、preview协议54/54 PASS（unit-tests-04.txt）。这不是native或30素材验收。
- 新增asset.import_mesh仅复用AssetEditor到全新项目目录；source/依赖租约与共享GltfParser节点环/depth/实例/元素展开预算，失败保留结构化恢复证据。
- 限定复核修复三处：重复节点放大/环在Parser前拒绝；Measure的当前源bounds与published CPU几何/ArtifactKey必须匹配才能布局；Move失败或postcondition不确定明确state_restored=false锁后续SDK写。
- CPU Measure显式准备一个mesh，无GPU/DDC写；256条内容proof缓存，默认metadata不全量导入。source_match未知不伪装为当前源画面。
- build01 FAIL：RapidJSON GetObject与Windows GetObjectW宏冲突，已改member iterator。
- build02 FAIL：新preview源码缺AssetEditor完整include、EditorApp构造异常清理缺preview完整类型，已补直接include。
- build03 FAIL：raycast调用未导出的Transform.ToMatrix，已按同一行向量顺序使用公开Math组合。
- build04默认Debug已通过，相关targets在编译；为确保证据含编译期间到达的source/deps读租约与Move恢复分支，最终还需run05增量收口再复制snapshot01。
  原失败日志/原preset恢复路径保留；M2 snapshot03未覆盖。此时未跑M3 Editor，不能签native PASS。
- API-smoke driver具备真实导入/Measure/候选预算拒绝、snap proof、ground/seed/间距、preview/apply/Undo/保存重开、Move/源更新/delete stale、PNG与串行CLI。
  --smoke-only显式不满足30许可素材与语义park/room gate。用户正在准备资源，下载暂停，未拿到正式素材目录。

下一步：源码冻结，完成最终增量构建与必要CPU/GPU回归，再全后台API-smoke；待用户资源后完成full inventory场景。M3 IN_PROGRESS，不进入M4。
### M3 resource and first native-run checkpoint

- 用户提供 `D:/Downloads/AiluEngine_Free_3D_Assets`，资源阻塞已解除。下载继续暂停，D源包不修改。
- `m3/sources/curated-20261216-01/inventory.json` 有30候选：15个KayKit树、9个Kenney桌、6个Kenney椅；各自CC0 notice/source/dependency SHA保留。
  Kenney GLB在F派生目录拆为gltf+bin，明确记录KHR_materials_unlit→现有PBR的差异，非改扩展名或假模型；KayKit源与依赖原样复制。最终尺寸/画面仍需native验。
- run04默认Debug PASS，AssetDiagnostics test缺ComponentEditorHelpers三个链接符号，补实际owner源；run05该闭包已过，新增Mesh raycast测试缺SceneService符号；run06直接加全SceneService又引Dock/FirstPerson符号。
  现在将原raycast实现独立production Geometry TU，Editor和smoke共用RegisterGeometry，不删原ray/stale断言，不扩整套UI依赖。
- snapshot01明确为run06 Editor/Engine有效快照（Mesh target仍FAIL），用于尽早真实接口反馈；不是最终全PASS二进制。
- semantic-run-20261216-01 FAIL：隐藏审计与glTF循环/重复展开拒绝通过；随后有效repo Sentry导入报Mesh material dependency unavailable。
  源文件原就无材质，验收未strip。源码定位AssetEditor先排Mesh再Material、先绑定新GUID再按原序保存，引用目标尚未发布。
  已修普通owner依赖发布顺序（Material/Skeleton→Mesh→Clip）、保持原返回对象、逆序清理新输出；新增真实AssetPersistence导入/重开回归待运行。
- CPU native-regressions-01：Catalog PASS166 records、Scene PASS189 checks；Diagnostics AV，由CDB定位无EditorApp时仍挂UI进度，已仅守卫观察者。
  gltf-regression-01独立CPU PASS；这些证据对应snapshot01 Engine，导入owner修复后需最终匹配新Engine重验。
- 所有失败日志/CDB/partial outputs保留；driver清理异常不再掩盖首错，不绕过SDK写锁或在旧partial目录重放。

下一步run07集中收口（含资产持久化回归），最终匹配快照上后台full inventory重跑、查看缩略图/park图像，M3仍IN_PROGRESS、不进入M4。
### M3 snapshot03 / automated chain checkpoint

- run08 Debug与全部相关targets PASS；最终当前snapshot03 Editor56C98BFB…、Engine719B98C7…，同Engine的有效CPU证据按实际owning source匹配复用，变化的Diagnostics另复跑。
- CPU Catalog166 records、Diagnostics48、Scene189、Gltf、Persistence118 PASS。新真实import case从不支持GPU的CPU host迁至既有HiddenCompat Mesh host，未绕CPU guard；Mesh 79 checks PASS，含Material GUID/slot/deps、ray/stale。
  Mesh窗口1376次20ms抽样均hidden/非前台；首个wrapper因PS变量大小写冲突启动前失败保留，未声称其启动了进程。
- 几何与完整来源proof已分层：geometry_source_matches严查当前source/type/edit/Ready和CPU位置索引；snapshot_source_matches另要求完整key/native artifact。
  direct authoring发布没有Loader key不是几何错误，也不被伪装成完整来源匹配。运行中真实改源几何未重导入会被布局拒绝，源恢复后重测通过，scene revision不变。
- semantic run03/04/06是driver契约假设失败：不支持的全局dependency complete、FBX已知source证明、AABB零厚度。保留unknown/原生padding真实字段，按当前公开事实验证核心GUID边/真实glTF几何/triangle hit，原run仍FAIL。
- run05发现真实SDK重复Capture丢thumbnail ref，已按相同_ThumbnailProof保留并加回归；run07发现stale plan先查地面再查Scene导致错误层级，已复用M1_CheckScene先拒绝并加回归。
- run08为Stage丢index的fixture接线失败；run09成功导入30但后台publication1→2使旧只读测量token失效，已仅在GUID/URI/type/edit/source全部未变且pub严格前进时有界重观察，保存重试证据，不能用于持久写。
- 当前Python 59项（unit-tests-07）通过。所有原失败、SDK锁写、partial产物保留，未追记原run PASS。
- semantic-run-20261216-10 自动完整链路exit0：30导入/标签许可、三查询/缩略图、seed/ground/pivot/spacing、18个Park布局、资产引用复用、CLI、保存新Editor重开与材质GUID/slot/deps一致。
  root与验收agent实际查看semantic-park.png后视觉未通过：ground近白过曝，furniture/path不可辨；3个真实灰色mesh缩略图形状可辨，不能据此声称源颜色正确。
  该run保持AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED，整体M3未PASS。将只调整fixture正常灯/材质/相机再拍图，数值/持久化断言不放宽、不改Renderer。

下一步：视觉run11 wide+furniture近景实际审查、收录时延与限制、最终diff/证据聚合；M3仍IN_PROGRESS，不进入M4。
## 2026-12-16 M3 final acceptance — PASS

本节替代以上未完成检查点的当前状态，保留每次原始失败，不追改旧 run 结论。M4 未读取或实施。

### Delivery / decisions

- 独立工作树 `C:/Users/liusongchen_e/.codex/worktrees/game-creation-m1/AiluEngine`，分支 `codex/game-creation-m1`，M2 baseline `57c03709ce9fa4657c0b316bc6e92c4078a09b30`。
- 派生 JSON catalog、独立有 provenance/revision 的 labels、CLI/search/refresh/Measure、原生 top-N PNG contact sheet；AssetSystem 保持权威。
- PlaceOnGround / PlaceAlongPath / seeded Scatter 编译为 M1 普通 Plan，保留预算、精确 scene/asset revision、preview、Undo、save 边界。
- 复用 AssetEditor import/move、CPU PrepareMesh、既有三角形 trace、AssetPreviewGenerator/ImageCapture；没有 Engine AI/Python 或第三方 Python 依赖。
- 几何 proof 与完整 snapshot 来源 proof 分开。未知完整来源不冒充 matched；已改源但未重导入的旧 resident 几何被拒绝布局。
- 用户 `D:/Downloads/AiluEngine_Free_3D_Assets` 不修改。30 个 CC0 实际模型为 15 KayKit 树、9 Kenney 桌、6 Kenney 椅，notice/source/dependency SHA 在 inventory。
  Kenney GLB 在 F 盘派生为 glTF+BIN；保留原/派生 hash，明确 KHR_materials_unlit→当前 PBR 差异，不声称材质完全等价。未下载 ZIP。

### Final validation

证据根：`F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3/`。

| 层级 | 结果 | 证据 |
|---|---|---|
| Python 协议/目录/预览/布局/CLI | PASS 59/59 | `unit-tests-07.txt` |
| Debug 编译链接 | PASS 默认及六个相关 targets | `build-20261216-08/logs/build-complete.json` / `build-debug.log` / `build-targets.log` |
| CPU Catalog / Scene / glTF | PASS 166 records / 189 checks / glTF | `native-regressions-02/result.json` 对应三项；不用该 run 的旧 Persistence 失败作为 PASS |
| CPU Persistence | PASS 118 checks | `native-regressions-03/result.json` |
| CPU Diagnostics | PASS 48 checks | `native-regressions-04/result.json`，使用最终 exe |
| 原生 Mesh HiddenCompat | PASS 79 checks | `mesh-placement-02/run/report.json`，包含真实导入材质 GUID/槽/依赖和 ray/stale |
| 真实语义全链路 | PASS 自动断言 | `semantic-run-20261216-11/report.json`，原结果保留 `AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED` |
| PNG transport / 数值分析 | PASS 独立记录 | 同 run `capture-analysis.json`，两张 960×540 实图、hash及采样亮度；不从亮度推断品质 |
| 实图可读性 | PASS_FUNCTIONAL_READABILITY | 同 run `acceptance-evaluation.json`、`root-visual-review.json`，两位实际审查 |
| Cook / Player / 网页 A/B | NA 本阶段 | 未运行，不记 PASS |

最终 snapshot `binary-snapshot-20261216-03` 的 SHA256：Editor `56C98BFBBA83A5FABEFFD8133B30F07C6DDCE6156B8B5CCEE4E4597BDDFBD9FF`，
Engine `719B98C78F7F8FA9EE796EB836E9B9EA05CB0FE43CBC7E30396F773A5D1E8DE0`，
MCP `3125DDD2DEE1E1873963705DBEB327295A5ECD5AD5C7EC8A2B24D278714F7E9C`；完整 smoke hash 见 build-complete 与最终聚合。

30 次正常导入后执行三类实际查询、尺寸过滤、真实树/桌/椅缩略图；18 个 Park 实例（8 路径、2 桌、4 椅、4 树）复用资产 GUID。
同 seed 坐标一致；保守 AABB 底部相对真实 triangle hit 的计算误差最大 0.0m，最小计划水平 AABB 间距 0.485714m。
该数值不是逐顶点接触证明：已有 bounds 有约 0.02m padding，路径经正常 Plan 额外抬高 0.02m 避免共面。
布局保留 ManualKeep 和 smoke 实体；正常地面和相机将 Park 放在 z=60。保存新 Editor 重开后实体、引用、材质槽与依赖一致。
移动 GUID 跟随、改源拒绝、删除 stale、派生重建保留人工标签、错误/未知候选、Undo/冲突等断言有真实或单元证据，不用搜索速度替代安全性。

全景 frame 2246 / scene revision 16 / camera GUID `29c3b467-2fe3-4e52-9888-6c9c9dd082a0`，能辨认树冠、路径和两组家具；近景能辨桌腿和前后座椅。
全景 SHA `ffcde0109eae1fb12a2358aeb8c905bdd2088cb63e3d7e4a26fc6b3517ca27e3`，近景 `a1cbd7ac9982e05a6c3801ccfbdf4ece79edd8294a36f6cc0dd0816e4e06b45a`。
限制：平地、浅色材质、弱接触阴影；灰色原生 Mesh 缩略图证明几何可读，不证明源颜色或成品美术质量。

Editor 使用后台 SW_HIDE；run11 的 start/after_work/reopen 三点审计均 owned HWND hidden、foreground 非所属 PID，不能声称连续观测。
Mesh 宿主 20ms 抽样 1376 次 visible=0 / foreground-owned=0，仍仅为采样证据；未抢输入。

### Costs / failures / outcome

同机单次固定顺序样本：20 次实时 raw query 0.789571s/20 RPC，20 次 warm cached search 0.040658s/0 RPC；rebuild 5.435963s，
30 项显式测量/labels 的 semantic index 23.466786s；smoke layout 3.121557s、semantic layout 2.959805s。
查询新鲜度不同，冷成本与 ground 重检仍存在；没有稳定加速倍数、网页 A/B 或受控编译提速结论。
机制、取舍、对比与限制见 `Doc/performance/2026/2026-12-16-semantic-assets.md`。

保留 build01–07 的编译/链接错误、CPU 无 UI progress observer AV、错误 CPU graphics-host 的 Persistence AV、Mesh wrapper01 启动前失败及 CDB。
语义 run01–09 的实际导入顺序/SDK thumbnail/stale 顺序缺陷及 driver 契约/接线/publication 观察失败均保留，已分别修复并复测。
run10 自动断言成功但画面过曝不可读，整体未签收；run11 只调整正常 fixture 灯/材质/相机后实图通过，未降低数值、持久化或材质依赖断言。
最终聚合 `acceptance-summary-final.json`、完整 staged patch `final-source.patch` 和 `final-source-hashes.json` 位于证据根。

M3 所有必要 AC 已满足，状态 PASS；M4 仍 PENDING。无需为 M3 额外下载资源或手写资产描述。

## 2026-12-16 M4 implementation checkpoint

- Existing worktree/branch/HEAD verified: codex/game-creation-m1 / d1bf3564653740d168b50ed0c45f76909499c8ee; initially clean. Main checkout untouched.
- Minimal entrances: public asset.create ScriptAsset/InputAction/Prefab/Widget, ordinary scene transactions, Lua require, gameplay session, AiluBuild and standard Player.
- Cook does not infer require edges; controllers retain literal typed Script dependencies. Loaded module edits retain M2 restart_required.
- All M4 gates initially NOT_RUN; no M5 implementation. Parallel work scoped to SDK installation, thin Lua modules, native acceptance and Player helper.

### M4 verification checkpoint (not final)

- Five modules and SDK installer implemented. Two project-local samples share exact module hashes; literal typed Script refs close Cook dependencies.
- `m4/static-20261216-01`: Python66/66 and template static validation PASS.
- `m4/build-20261216-03`: Debug default + Editor/Player/AiluBuild and selected native targets PASS. build04 isolated Character fixture rebuild PASS. Final formatting-only PopContext build05 repeats default/selected targets PASS.
- Build01 failed AiluBuild FileAppender incomplete declaration; direct LogAppender include added. Build02 failed Physics3DScriptSmoke ScriptEntity incomplete declaration; direct include added. Original logs retained.
- CPU native-regressions01: ScriptRegression16/16, Physics3DScript PASS; two other commands returned usage (not PASS). Run02 Scene/Prefab189 PASS, Character reload fixture FAIL because its replacement chunk wrote a global at top level, forbidden by M2. Move version observation into on_create, retain all assertions. Run03 Character26 PASS. Final snapshot02 run04 all four PASS with Engine8778AF37… .
- Native run01 FAIL: on_create probe correctly rejected nested Scene mutation during initial Prefab loading. Probe moved to normal first on_update, no owner guard changed. Run02 native26 + both project saves/reopens, runtime behavior and standard Player/Cook PASS, visual still unaccepted.
- Run03 FAIL: palette import destination parent absent; create only the empty parent before public ImportMesh. Run04 both Editors PASS with actual palette colors and source Prefab seed retired via ordinary Undo. Its Player seal refused mismatched Engine versions while the final build updated mutable outputs. No mismatch check relaxed.
- Immutable `m4/binary-snapshot-20261216-02` now contains paired Editor/Player/AiluBuild/RuntimeSuite, same Engine hash. Current native-run05 uses it; no further builds or binary mutations planned.
- GameView activation + native HUD exact-text/layout readiness added before image capture; screenshot existence is not acceptance. Standard Player also checks actual entity GUID/position and deletion via owned snapshots, in addition to native key-caused events.
- All native launches hidden and use existing GPU/Desktop resource lock. Main checkout unchanged. M4 remains IN_PROGRESS; visual/final aggregation open; M5 untouched.

## 2026-12-16 M4 final acceptance — PASS

本节替代以上 M4 中间检查点；旧 run 保持原结论。只完成 M4，本轮不进入 M5。

### Delivery / decisions

- gameplay1.0.0 五个普通Lua模块、MIT license、source/hash/deps/API manifest。`Game.Kit().Install` 通过原生ScriptAsset owner独立/组合安装、依赖排序、复用GUID；人工修改/错误依赖冲突，部分失败保留receipts，无全局框架或Engine AI/Python。
- 两个独立项目安装同源五模块，实际共享camera/interaction/economy；movement仅training，placement仅park。控制器125/83物理行，五模块350行（314非空非注释行；不含SDK/测试）。
- GUID/revision、保存、Prefab和事务均沿既有owner；Prefab临时源实例经其唯一已知事务的普通Undo清理。运行放置只修改Play clone；失败/取消不收费、成功后扣费、移除释放occupancy且不退款。
- 唯一运行API补口 `input:pop_context` 调用既有InputSystem；AHT正常生成绑定。每场景一个输入owner，KitPark/KitTraining context，销毁清理。模块无native UI/input订阅，钱包/occupancy实例局部；stateful controller/module更新明确restart_required。
- direct typed Script/Prefab/InputAction字面量闭合Cook依赖，正式park包23资产，没有all-assets roots。manifest是派生记录，不编辑registry seed。项目运行无Toolkit/MCP/开发机源项目依赖。
- 原始小glTF调色板经普通ImportMesh形成Material；无下载/生图，D盘源包不改。源文件写前校验client write/unknown-write锁/项目Edit状态，独占新建；Build先完成原生owner写授权。额外权限保护负例单测通过，生成Lua/模块内容与实跑项目规范化换行后逐项一致。

### Final validation

证据根 `F:/AiluEngine/TestArtifacts/game-creation-toolkit/m4/`，聚合 `acceptance-summary-final.json`。

| 层级 | 结果 | 证据 |
|---|---|---|
| Python / 模板静态 | PASS67/67 / PASS | static-20261216-02 |
| Debug default + Player/AiluBuild/相关目标 | PASS | build-20261216-05；build03/04亦分别通过 |
| Lua / Physics / Character / Scene-Prefab | PASS16/16 / PASS /26 /189 | native-regressions-20261216-04 |
| 实际模块、两实例状态/事件、输入释放 | PASS26条原生断言 | native-run-20261216-05/probe |
| 两项目保存重开、玩法、停止重启、reload策略及UI handle换代 | PASS | 同run park/training report |
| 正式Cook + relocated standard Player | PASS16项，实际实体GUID/世界坐标/删除、原生键消息；Assets/Library/Config隐藏运行后精确恢复 | 同run park-player |
| capture transport / 数值 | PASS，单列 | native-visual-20261216-01/visual-report及两份analysis；Player manifests/pixels |
| 实图功能可读性 | PASS_FUNCTIONAL_READABILITY | root-visual-review-final.json；root与独立agent实际查看 |
| 网页A/B、全模板Player矩阵、前台物理输入 | NOT_RUN | 不计PASS |

不可变snapshot02的Engine SHA256 `8778AF37A28E599147B0342D1C18F7AB07E566A91FDBD1BFD3FA902730AEC72E`；Editor/Player/AiluBuild/RuntimeSuite配对一致，完整hash见snapshot02/hashes.json。
原生程序隐藏启动并复用Desktop/GPU锁；Editor审计点和Player按键guard均hidden/非所属前台PID。只声称采样证据与后台原生WM_KEYDOWN/UP，不声称前台物理输入或连续观察。

### Failures / known follow-ups / outcome

原build01/02、native01/03/04、CPU usage/Character失败均保留，原因及修复见上个检查点；不放宽余额、实体或生命周期断言。
强制960×540的Editor捕获漏HUD仍未修复、不计该路径PASS。原生866×478的两个Editor画面与正式Player1600×900均实际可读；验收脚本默认使用原生尺寸，不将此扩成任意分辨率矩阵。
occupancy仅本控制器格网；movement样例是非物理实体，物理对象需已有body回调。无通用碰撞/导航/存档/完成品美术保证；任意callback外部副作用没有全局rollback。
旧Debug退出的Type静态metadata分配提示保留，不声称全引擎allocator无泄漏；本阶段验证模块实例、UI handle与输入生命周期。
性能收益为源码复杂度与复用证据，无受控时延/网页A/B或稳定加速倍数。机制、取舍、对比和局限见 `Doc/performance/2026/2026-12-16-gameplay-kit.md`。

M4所有必要AC通过，状态PASS；本轮停止，不加载或实施M5。

## 2026-12-16 M5 implementation checkpoint

- 核对独立工作树干净，branch codex/game-creation-m1，HEAD fc3bea09f1b294286f0bf5cad1dddbed097d20fb。主工作区不改，不重建工作树。
- 已读当前README/progress/m5-ui-visual-authoring及UI架构/渲染验收skill。只实施M5，未加载M6。
- 并行实现WidgetBuilder、scoped视觉preset与原生验收；root整合M4 park案例、构建和最终证据。
- 初步入口：asset.create kind=widget、ui.describe/validate/patch/save/preview、普通Lua UI binding和M4模块；视觉preset仅现有可写light/camera fields，未支持的sky/postprocess字段明确unsupported。
- 引用的Doc/editor-theme-visual-validation.md在该checkout不存在；游戏内UI遵循现有game-ui/ui-layout owner及native测试，不修改Editor主题或UI renderer。
- 所有M5验收初始NOT_RUN，产物F:/AiluEngine/TestArtifacts/game-creation-toolkit/m5/独立run，默认build-debug与后台隐藏/共享资源锁。

### M5 first verification checkpoint

- WidgetBuilder和视觉配方模块已落地，static01 Python82/82 PASS；其后新增缺图像McpError来源定位负例，builder子集9/9 PASS，最终全套待收口。
- Build01默认Debug/Editor/Player/AiluBuild及WidgetValidation/Authoring/Runtime已编译，最后GameUIInputScalingSmoke使用RenderFeature完整类型却缺直接include，原FAIL保留；补直接include待build02。
- 源码确认ViewCaptureService已有严格UI复合/同run-step/readback元数据路径，但gameplay.capture未暴露widget_handles入口，M5验收不能假设已支持。正在现有owner加窄参数接通，不改Renderer、不新增capture框架。
- M5 Widget原生创建/真实点击/Player、3D预设对照/2D sprite、实际视觉仍NOT_RUN，未签收。

### M5 final verification checkpoint (not final)

- Build02/03/04 PASS；仅 build-debug。最终 snapshot03 与先前CPU/GPU测试的 Engine SHA256 同为 3748A4A5654B4EB8C2AD24F8A08F75C6C38B7867252208C32F1ADBD7601B5752，后两次仅调整 WidgetEditor 测试。
- CPU WidgetAssetValidationSmoke/WidgetAuthoringSmoke PASS；完整 GameUIRuntimeSmoke/GameUIInputScalingSmoke PASS。static04 Python84/84 PASS。
- presets-run01 FAIL缺Test import路径，run02 FAIL texture/source文件名不匹配；run03真实应用/恢复/冲突/保存重开/固定相机capture/2D数值 PASS，独立 visual-review01/presets.json 实图审查 PASS（基础可读性，非商业画风或丰富阴影证明）。
- ui-run01 FAIL因无效0 layout token，改为合法过期revision而保持冲突oracle。run02 FAIL真实UI callback直接spawn导致render读取dirty transform，改为有界请求于on_update消费。run03 FAIL把被Win32限制的请求尺寸当实际尺寸；读取effective窗口rect修复。run04 FAIL native slot默认随机name导致相同AST冲突，改为稳定node_id.slot。run05 FAIL连续缩放触发现有32-size/face缓存；统一20/24字体后run06连续三比例、native UI事件、Cook/relocated标准Player PASS。
- run06实图提示新增Extra按钮无行为；run07补齐真实status事件并通过，但标签替换未生效仍是Extra。run08修正为Status并重新完整验收中；不修改旧run结论。
- ui-run-editor01真实WidgetEditor打开/编辑/保存已通过，全局ReloadAsset返回false使该run FAIL。最终测试改用原生WidgetAssetHandler Prepare/Load从真实磁盘重读，并单独真实Editor重开；此最终原生执行尚NOT_RUN。
- 所有上述原生Editor/Player隐藏启动、复用Desktop锁，无前台/光标输入。Player只声称后台Tab/Enter提交；语义pointer_click/hit-test与物理指针证据分开。
- Next: 完成run08、最终WidgetEditor磁盘读回、最终实际图片复查、文档收口/diff/提交。M5仍IN_PROGRESS；M6未读取或实施。
## 2026-12-16 M5 final acceptance — PASS

本节替代以上 M5 中间检查点，不改旧 run。Current Milestone 保持 M5 PASS；本轮停止，不进入 M6。

### Delivery / architecture

- 外部 typed Widget AST、Text/Image/Button/ProgressBar、Canvas/Border/Row/Column及dashboard/pause_menu helper；编译为真实WidgetAsset，node/slot身份稳定。HUD12节点、menu6节点，重复原生create复用asset/element GUID；新增Status按钮后保留手工TitleText文本和slot。dirty/stale/revision、非法slot/重复id/错误图片都有正式诊断。
- UI修改、Undo、保存、Script资源、Prefab放置和视觉属性全部沿既有owner；唯一生产C++补口是gameplay.capture可选live widget_handles及run/step/lifetime检查，复用既有ViewCaptureService合成/metadata/readback。未改Renderer、Engine AI/Python或新增持久框架。
- 三种视觉recipe管理显式工具灯和选定相机projection；preview列affected fields，手工字段/Scene revision冲突，重复no_change、无重复实体，restore仅捕获范围。sky/IBL、fog/AO、bloom/tone、exposure/quality保留并诊断。字体统一20/24，继承现有theme与按钮状态，不改Editor主题。
- 普通Lua消费M4 economy/placement、借用Scene HUD、拥有独立pause menu；实际按钮提交建造请求于on_update消费，成功生成才扣费。热重载重绑后一次click只产生一次事件，旧menu generation退休；购买后的不可迁移状态明确restart_required。

### Validation layers / evidence

所有路径以下均相对 `F:/AiluEngine/TestArtifacts/game-creation-toolkit/m5/`。

| 层级 | 最终证据与结果 |
|---|---|
| Python | static-20261216-04/tests.log，84/84 PASS |
| Debug build | build-20261216-04/result.json PASS；默认ALL_BUILD及Player/AiluBuild/定向UI targets，命令仅cmake --build --preset build-debug |
| CPU原生 | cpu-regressions-20261216-01：WidgetAssetValidationSmoke、WidgetAuthoringSmoke exit0 |
| 完整GPU runtime/input | gpu-regressions-20261216-01/run-01/result.json，两项完整smoke PASS，无script-only跳过 |
| 实际WidgetEditor | ui-run-editor-20261216-02/lifecycle-01/report.json，28 checks PASS；Registry打开真实Editor、编辑publish/save、WidgetAssetHandler从磁盘重读并Editor重开；原始树/GUID不变 |
| 实际UI与三比例 | ui-run-20261216-08/report.json：保存重开、native preview、真实语义hit/click、余额100→75/设施1/容量8、Status事件、暂停冻结/恢复增长、reload与capture负例 PASS |
| Capture transport/数值 | 同run08，实际856×478、771×478、602×478；Widget metadata与layout revision/frame/PNG核对，控件ROI非空；pause捕获同时绑定HUD/menu |
| Cook/标准Player | 同run08/player/player-report.json PASS；Cook21资产，relocated标准Player，Assets/Library/Config不可用后后台Tab/Enter建造/暂停/恢复与事件断言；源目录指纹恢复 |
| 预设原生/capture/数值 | presets-run-20261216-03/report.json PASS自动层；同一3D固定视角960×540，保存重开一致；2D原生Sprite+正交，亮灯前后中心ROI差值[0,0,0] |
| 实际实图审查 | visual-review-20261216-01/ui-final08.json、presets.json，独立实际打开图片 PASS；root另检最终HUD/暂停及预设 |

最终不可变 binary-snapshot-20261216-03：Editor SHA256 0EBF9EA91AE8CCDCC55EFD6268AB7A5927F3F9D9FC2B00A470ECD1A24884CCA3；Engine SHA256 3748A4A5654B4EB8C2AD24F8A08F75C6C38B7867252208C32F1ADBD7601B5752。CPU/GPU/preset早期snapshot使用同一Engine；后续Editor改动仅测试扩展，生产capture代码未变。最终汇总 `final-20261216-01/acceptance-summary.json`。

### Limits / retained failures / next step

- 所有旧FAIL与AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED保持原样，原因和修正见上个checkpoint。Build01缺include、UI01–05、presets01/02和WidgetEditor01失败均未改预期或回填PASS；run06/07为较早内容，最终以run08和独立审查为准。
- 背景Player输入证据是键盘Submit；Editor pointer_click是正式语义路由。前台物理指针、Dock可视交互、B1主题重新验收及网页A/B为NOT_RUN，不冒充上述证据。
- WidgetEditor02实际编辑器实例无Dock/Focus，visual_acceptance仍NOT_RUN；游戏内UI视觉单独由实际GameView/Player图像验收。
- 窄窗口HUD遮挡部分左侧场景；普通scale mode并非完整responsive布局。20/24字体完成三比例，但任意大量连续缩放仍受现有32-size/face缓存限制。
- 视觉只证明本Debug/DX12/GTX1050简单场景的基础主体可读；不保证丰富阴影、商业画风或任意场景的雾/曝光。2D使用已有默认atlas作测试图，不是新美术资源。
- 性能机制、失败尝试和证据等级见 `Doc/performance/2026/2026-12-16-ui-visual-authoring.md`，无耗时加速倍数或网页A/B结论。
- M5必要AC全部满足；下一步仅diff审查/本分支保存提交。本轮不读取或实施M6。

## 2026-12-17 M6 final acceptance — PASS

本节为 M6 最终状态。同一独立工作树 `C:/Users/liusongchen_e/.codex/worktrees/game-creation-m1/AiluEngine`，分支 `codex/game-creation-m1`（主 `.git` 实际基线提交 `389fc74acefd32cdeb1bc75d2d3e819343d83cf4`，handoff 所述 `d1bf3564` 为早期 M3 提交；OneDrive 剥离了 `.git/worktrees/AiluEngine11` 的无扩展名元数据，通过 `GIT_INDEX_FILE` + `--git-dir` 只读核对 diff，未改主工作区）。本轮停在 M6 PASS，不进入 M7。

### Delivery / architecture

- 版本化 JSON Playtest Spec 与 Python Runner（`Tools/GameCreation/ailu/playtest.py`、`Game.Playtest()`、`ailu playtest`、`ailu playtest-validate`、`Tools/GameCreation/playtest.md`），复用现有 `gameplay.*`、`ui.interact`、`editor.observe` 和 `render.capture_view*`，不增加模拟时钟或引擎内解释器。
- 两个无需手工逐条 MCP 调用的真实场景：`examples/playtest/park_playtest.json`（146 步，建造/余额/游客/暂停/恢复/7 次 `ui.interact`、4 截图）与 `examples/playtest/training_playtest.json`（45 步，5 次 Harness action 注入、角色移动、代币购买与相机轨道，3 截图）。
- 红绿修复验证：`park_green_1` PASS（`spec_hash=362c35c980f9...`）→ 注入扣费 bug（`25 → 35`）后 `park_red` 在第 4 步 `build_1` FAIL（预期余额 `75` 实际 `65`，冻结 `spec_hash` 不变，`first_failure_diagnosis_seconds=1.3349s`，含 `failure_build_1.png`）→ M2 `asset.write_script` 修复后 `park_green_2` 同 `spec_hash` PASS → 新 Editor 进程重开 `park_reopen` 同指标与事件序列 PASS。
- 生产侧边界与生命周期修复：
  - `Engine/Inc/UI/GameUI.h` / `Engine/Src/UI/GameUI.cpp`：`GameUIService::UpdateSceneOwnership` 增加 `_is_updating_scene_ownership` 防重入守卫并延后 `_auto_scene` 赋值至 `LoadSnapshot` 返回后，消除逐出后重新同步加载 HUD 触发 `OnAssetReloaded` 重入生成双份 HUD 问题（该问题曾在 `playtest-run-20261217-05` 复现）。
  - `Engine/Inc/UI/Widget.h` / `Engine/Src/UI/GameUI.cpp`：`GameUIService::Interact` 在合成 `pointer_click` 前调用 `Widget::ResetClickState()`，避免定步高频点击误触发 `kMouseDoubleClick`。
  - `Editor/Src/Automation/AutomationGameplayService.cpp`：`HandleStart` 与 `HandleStop` 失败路径确保调用 `RemoveHarnessInput()` 清理 `"GameplayHarness"` 输入上下文。
  - `Test/GameUIObservationSmoke.cpp`、`Test/CMakeLists.txt`：补全直接 `#include "Render/Features/RenderFeature.h"` 及缺失测试链接源使完整 Smoke 目标在 `build-debug` 编译通过。

### Validation layers / evidence

以下路径除标注外均相对 `F:/AiluEngine/TestArtifacts/game-creation-toolkit/m6/`：

| 层级 | 最终证据与结果 |
| --- | --- |
| Python 单元/CLI 合同 | `python-unit-tests-02.log`，95/95 PASS（4.287s）；覆盖 spec 校验、步进语义、`run_instance` 防劫持、截断拒绝、busy/non-edit 拒绝、超时取消清理与 `playtest-validate` |
| Debug 构建 | `build-20261217-06/result.json` PASS（117.60s）；命令仅 `cmake --build --preset build-debug`；原 `CMakePresets.json` 已恢复、无临时 `CMakeUserPresets.json` 残留 |
| 原生 CPU 回归 | `native-regressions-20261217-04/result.json` PASS：`Test --automation-security-tests`、`ScriptRegression`、`Physics3DGameplaySmoke`、`PhysicsObservationAutomationSmoke`（379 checks）全 exit 0；`GameUIObservationSmoke` 与 `GameplayPhysicsObservationSmoke` 仅验证编译链接（有硬编码输出前缀守卫） |
| 原生 GPU 回归 | `gpu-regressions-20261217-04/result.json` PASS：`GameUIRuntimeSmoke` exit 0（隐藏窗口 + Desktop 锁） |
| 完整 Playtest 验收 | `playtest-run-20261217-07/report.json`（`AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED`）：`park_green_1` PASS（146 步/4.46s/32.74 sps/102 RPC）、`park_red` 预期 FAIL（第 4 步/1.80s/39 RPC/1.33s 首错定位）、`park_green_2` PASS（146 步/3.94s/37.04 sps/102 RPC）、`fail_cleanup` & `post_fail_verify` 零残留且 `scene_revision` 9→9、`park_reopen` PASS（146 步/4.37s/33.42 sps/102 RPC）、`training_green` PASS（45 步/2.74s/16.40 sps/59 RPC）；`FileAppender_log.txt` 重复 HUD 警告为 0；7/7 隐藏窗口桌面审计全 `visible=false` |
| 实际 PNG 视觉审查 | `visual-review-01.json` PASS：直接读取并核对 7 张关键 PNG（`park_green_1` built/paused、`park_red/failure_build_1`、`park_green_2/built`、`park_reopen/built`、`training_green` moved/camera_orbited），HUD 数字/状态/布局、红灯 `Balance: 65` 与相机旋转均与断言一致 |
| 汇总报告 | `acceptance-summary-final.json` |

最终不可变二进制快照 `binary-snapshot-20261217-04`：`Editor.exe` SHA256 `9B730B4FBBF481C42D8C37415D90B88523114E14E27A3C98A22DAA3CD5ADAE01`；`Engine_d.dll` SHA256 `5666A589F958DB0589E896A777B166381DDEFD89560B76179D2BE76164B8D80D`；`AiluMcpServer.dll` SHA256 `3125DDD2DEE1E1873963705DBEB327295A5ECD5AD5C7EC8A2B24D278714F7E9C`。

### Limits / retained failures / next step

- 历史失败均按原样保留，未改写或追记 PASS：`build-20261217-01..03`（测试编译缺口）、`playtest-run-20261217-01..03`（`ResetClickState` 与 spec 诊断迭代）、`playtest-run-20261217-05`（暴露出 `GameUIService::UpdateSceneOwnership` 同步重载重入双 HUD 缺陷）、`gpu-regressions-20261217-03`（误传 `run.txt` 文件路径给 `GameUIRuntimeSmoke.exe`）、`playtest-run-20261217-06`（误传 `AiluMcpServer.exe` 给 `dotnet`）。
- 测量采自 Debug/DX12 隐藏窗口运行，未测 Release 吞吐或逐帧无批处理 A/B 基准；`GameUIObservationSmoke` 与 `GameplayPhysicsObservationSmoke` 仅验证编译链接。
- 性能工程笔记见 `Doc/performance/2026/2026-12-17-playtest.md`。M6 所有必要 AC 已满足；下一步由用户决定是否继续进入 M7，本轮停止。