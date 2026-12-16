# Game Creation Toolkit · Progress

## Current Milestone

**M1 — Creation SDK / CLI · PASS（M2 尚未启动）**
M0 由用户明确 USER_SKIPPED；无待执行 M0 文件。M1 从现有工具/真实场景切入，不组织基准研究阶段。

## Progress

| Milestone | Status | Evidence / note |
|---|---|---|
| M0 | USER_SKIPPED | 2026-12-16 用户要求跳过 |
| M1 | PASS | acceptance-final-07 + prefab-01；全部必要 gate 通过，见最终记录 |
| M2 | PENDING | M1 PASS 后 |
| M3 | PENDING | M2 PASS 后 |
| M4 | PENDING | M3 PASS 后 |
| M5 | PENDING | M4 PASS 后 |
| M6 | PENDING | M5 PASS 后 |
| M7 | PENDING | M6 PASS 后 |

M1 已签收；历史失败及修复按时间保留，最终证据见文末。M2 保持 PENDING，未读取或实施其内容。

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

M1 无未解决 blocker；所有必要 gate 已通过。历史阻塞见下方检查点。

## Next Step

M1 已完成。本轮止于 M1；后续从 M2 恢复时读取 README、progress 和 m2 文件。本轮未进入 M2。

## Outcomes / Known Follow-ups

已交付标准库 SDK/CLI、共享 MCP transport、短文档与示例，以及真实场景/Prefab 验收。网页 A/B 未执行，shader 参数编辑与成品美术不属于本次交付。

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
