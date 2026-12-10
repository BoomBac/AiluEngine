# M8 authoring refinement — Scene defaults, inheritance and centralized groups

## Purpose / Scope / Non-goals

2026-12-09 用户要求降低逐实体配置负担，落地场景默认策略、实体继承、集中配置组、批量配置和少量例外。新增 Scene Settings Dock 窗口，Streaming 是首批设置。
不做自动空间分区、磁盘切块、新资源管理器、新线程池、通用设置插件框架或新 Undo 系统；不启动前台测试，不提交/推送。

## Architecture Constraints

- SceneMgr 仍拥有唯一 runtime scheduler，AssetSystem 仍是唯一加载/驻留权威；配置组只拥有值与 GUID。
- 原子调度单位继续是一级实体及其安全完整子树。命名配置组统一多个子树的策略与成员，各子树独立按自己的 bounds 调度。
- 策略优先级：根显式例外 → 命名配置组 → 场景默认。子实体继承原子根，不创建相互冲突的局部调度策略。
- 旧场景缺字段仍常驻；0/1/2策略编码保持，Inherit新增编码。显式常驻例外必须能够序列化，不因省略默认字段丢失。
- 场景默认仅让可安全卸载的静态子树流送；已知动态不安全内容保持常驻并显示原因。显式不安全策略/未知组件/Prefab/跨组引用仍按实际安全校验处理。
- Editor 和 Automation 共享 authoring validation/mutation；批量去重并先验证全部输入，失败不改变内容/dirty/revision/Undo。一次用户操作是一条 Undo。
- 场景设置不复制到每个实体 Inspector。多选 mixed 值明确，批量只改用户编辑的字段，不复写各根 bounds。

## Baseline / Target Outcome / Relevant Files

- master / HEAD `589402058fb40282d97507db31533059b11668f9`；已有43个 tracked/untracked dirty文件快照保存在本轮 baseline/，Library原目录保留。
- Evidence: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M8_Authoring_20261209_01/`。
- 此前337/42与BuildGraph结果仅对上一轮身份有效。本轮新增行为必须新验证。
- Engine: AssetDocument、Scene/EntitySerializer、SceneStreamingSystem、BuildAssetGraph（按需）。
- Editor: SceneStreamingAuthoring、AutomationSceneStreamingService、SceneSettingsWindow、ObjectDetail、SceneStreamingWindow、Window菜单。
- Test: SceneStreamingSmoke、SceneStreamingAutomationSmoke、BuildAssetGraphSmoke及其现有 CMake targets。
- Docs: asset-system、scene-ecs、scene-streaming-automation、当前 M8 README/progress/阶段文件。

目标：普通实体无需逐项配置，统一场景设置即可为安全内容提供默认；可集中创建/维护命名配置组、批量加入/移出和改策略；少量例外可清除并恢复继承；保存重开与 Editor/Player/Agent使用同一解析结果。

## Milestones / Current Milestone / Progress

当前仍是 M8，内部仅按“值契约/继承解析 → 共享批量 authoring/API → 设置窗口与 Inspector → 集中构建和必要后台验收”实施，不另开下一 Milestone。
源码、静态集成审查、正常 AiluHeadTool 生成、Debug产品/测试构建及必要后台CPU回归已完成。完整 M8 验收仍开放，不进入下一阶段、不归档。

## Decision Log

- 用户明确授权扩展旧 M8 authoring 语义，旧“不增加M7策略”的限制按本次授权调整；不扩大到自动空间分区。
- 命名配置组与原子生命周期组职责分开，避免远处分支被强制合成一个大 bounds 与巨大加载原子组。
- 运行时默认策略图不在 budget override 中无验证重算；若未实现安全重建，runtime configure 拒绝改变 default_policy。
- 无关 Progress/Asset UI/PSO dirty 改动保留；源/binary身份按本轮实际结果封存。

## Surprises & Discoveries / Validation

静态审查已修正：省略纯继承行同时保留旧显式常驻/自定义距离；禁用态仍先验证根与成员拓扑；只含派生 bounds 的行不当成例外；基于完整预期状态而非不可逆递增 revision 验证连续 Undo；Automation list 只读早退；原生和 Automation 分别使用既有 history adapter，共享同一业务状态。
必要 CPU 检查覆盖旧字段兼容、显式常驻保存、默认/组/例外优先级、动态安全常驻、根规范化与去重、批量全或无提交、mixed字段保留、Undo/Redo、save/reopen与 runtime一致性。
统一 AiluHeadTool 正常生成链后使用 `cmake --build --preset build-debug` 指定实际产品与三项必要 smoke目标；Player/AiluBuild 的 EXCLUDE_FROM_ALL 需要显式目标。
原生 CPU测试全部 CREATE_NO_WINDOW，cwd/fixture/log/hash在本轮 F盘目录；不重复未改变且已通过的独立检查。

### Build and failure resolution

- 正常AHT生成新窗口与持久化结构，未手改generated文件；SceneSettingsWindow基类为DockWindow。
- 首次集中build-debug-01在Engine链接报LNK1180磁盘空间不足。保留已编译对象，本次命令增加`-- /p:LinkIncremental=false`后成功链接；未删除无关产物、未改持久构建配置。
- 后续定点编译修复：Automation RootsResult前置声明、匿名namespace调用ValidateConfigurationGroups补类限定、SceneStreamingWindow详情format参数顺序。build-debug-05产品/三测试目标全部exit0；新增字段保留回归与夹具修正仅补编对应smoke。
- background-01：BuildGraph PASS；核心因复用上次失败error文本、Automation因新增夹具未先禁用streaming而失败。清理测试前置状态，保留策略/原子性断言。
- background-02：核心189与Automation42发现真实生命周期回归：配置根保护误拦截InstantiateEntities恢复层级，导致完整Scene重开失败。Reparent/RestoreHierarchy/RemoveObject在既有validated entity mutation事务内允许内部操作，事务外保持保护；同样覆盖命名组runtime load/unload。
- 最终build-debug-09重新完成Editor、Player、AiluBuild及三smoke目标，exit0。Engine变更后不复用旧BuildGraph PASS，三项全部重跑。

### Final necessary background validation

| Check | Final result | Scope |
|---|---|---|
| SceneStreamingSmoke | PASS, 352 checks | 旧字段兼容、默认/组/例外优先级、常驻安全回退、层级保护、现有2048实体/20轮CPU整合与删除 |
| SceneStreamingAutomationSmoke | PASS, 74 checks | 批量根归一/去重、空批次拒绝、字段保留、NaN全或无、Inherit清例外、组create/list/update/unassign、只读list无history、save/reopen、连续native Undo/Redo、runtime session/source ownership |
| BuildAssetGraphSmoke | PASS | 完整文档闭包、CPU诊断与确定性report回归 |
| Identity / diff | PASS | source/binary drift0，Engine DLL四处一致，diff --check通过，9个无关dirty文件逐字节保留，master/HEAD/index未改变 |

最终证据：`background-03/summary.json`、`source-identity.json`、`binary-identity.json`及task根`final-validation.json`。均在本轮F盘目录。
三smoke均CREATE_NO_WINDOW；未启动Editor/Player应用或任何前台输入/截图。Player结果仅为产品构建和CPU SceneMgr入口，不代表实际Player交付验收。

## Known Follow-ups / Outcomes / Resume Protocol

M6/M7原GPU/视觉/性能缺口与M8完整UI/真实GPU/strict package/实际Player矩阵继续保留。本轮禁止前台，不以编译或CPU子集宣称这些门槛PASS。
本轮目标已实现：场景默认＋继承＋集中分组＋批量少量例外；无自动空间分区。无commit/push，保留已有dirty工作。
恢复读 README、progress、m8、本文件与本轮final-validation.json，核对实际源/二进制；未改变且已通过的CPU子集不重复。计划保持active直到完整验收或用户明确放行。
