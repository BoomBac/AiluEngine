# M3a · 收敛通用资产创建、保存与登记

## Purpose

按用户在 M3 后的修正要求，把 Widget 中的通用持久化流程收敛到资产层。先独立验收和提交，再继续 M4；不合并主分支。

## Scope / Non-goals

范围：通用新建/原地登记、单文档/索引保存、失败传播与待保存队列生命周期；迁移现有 Editor GUI/自动化创建入口，移除 Widget 专用持久化。
不重写 importer/Cook，不另建 Authoring 框架、数据库或全局服务，不改变既有资产格式；保留低层 CreateAsset 的内存注册兼容语义。

## Architecture Constraints

ResourceMgr 作为既有 orchestration facade 组织候选创建、handler 保存、索引持久化与发布；类型特有对象构造/验证仍由 factory/handler 负责。
通用新建不覆盖已有资产；原地登记保留 GUID，冲突不重分配。调用者主线程执行，不让后台 worker 或 Editor 类型进入 Engine。
单文件保存使用同目录候选和替换，不宣称跨资产文档/索引多文件完全原子；失败不发布未持久化候选，不留下 pending 裸指针。

## Baseline / Target Outcome

基线 `d29eef3d`；沿用同一独立分支、隔离 worktree/build/artifacts 和本地 presets，后者不提交。
目标：Widget、Input、Script 等使用同一提交/登记流程；GUI 与自动化传播失败；WidgetAuthoring 仅剩构造、控件树校验及同内容复用策略。

## Relevant Files

- `Engine/Inc|Src/Framework/Common/ResourceMgr.*`：通用入口、保存/索引、队列与发布。
- `Editor/Src/Assets/WidgetAuthoring.cpp`、`Editor/Src/Widgets/AssetBrowserOperations.cpp`、`Editor/Src/Automation/AutomationContentService.cpp`：调用迁移。
- `Test/AssetPersistenceSmoke.cpp`、既有 Widget/BuildAssetGraph/PackageBuilder 定向测试。
- 长期事实见 [asset-system](../../../architecture/asset-system.md)、[content-authoring](../../../architecture/content-authoring.md)。

## Milestones / Current Milestone

本文件是 M3 与 M4 之间的独立修正阶段 M3a，当前 **Accepted**（核心 API/持久化与调用迁移范围）。通过并提交前不实施 M4。

## Progress

- [x] 核对通用与 Widget 现有流程，确认通用职责错放。
- [x] 通用候选创建/保存/原地登记与保存失败传播。
- [x] GUI/自动化迁移，删除 Widget 特殊持久化。
- [x] 多类型正负例、重开/队列/失败恢复、Debug 构建与既有回归。
- [x] 更新架构/执行记录，核对差异；独立提交后进入 M4。

## Decision Log

- 新增 `ResourceMgr::CreateAndSaveAsset`、`RegisterAssetDocument` 与共享项目可写路径解析；结构化结果表达失败，不复制每种资产的提交实现。
- 通用 Create 严格拒绝重名；Widget 的相同内容幂等属于外层创作策略。低层 CreateAsset 继续服务原有内存注册场景。
- SaveAsset / SaveAssetDB 各自原子替换单文件；SaveAllUnsavedAssets 返回失败并保留待重试项目，unregister 清理 pending 指针。
- 类型特有 Mesh/Shader metadata 仍由共享 candidate helper 保留；单输出 Texture/Audio metadata 就绪后复用同一提交，多输出 importer 保留原批次编排并传播失败。
- 本阶段没有 UI 几何/主题/公开请求 schema 改动，必需门槛为通用 API/持久化、Widget 适配器定向回归与 Editor 编译；额外真实 Editor 集成因机器共享桌面锁未运行，不以源码/编译替代其结果，后续 M4 运行时补做。

## Surprises & Discoveries

M3 的 WidgetAuthoring 包含通用路径/GUID/持久化/发布，而其他创建入口仍忽略 SaveAllUnsavedAssets 的失败。
旧创建队列持有裸指针，不能在失败后注销资产却保留 pending 条目；现有 Mesh/Shader 的额外 metadata 也必须随通用候选保留。

## Validation

验收门槛：至少 Widget/Input/Script 三类共用入口；创建和原地登记重开后 URI/GUID 稳定，冲突不覆盖/重分配；
文档或索引写入/替换失败保持旧字节、无半登记/临时残留，修复后重试成功；pending 注销/失败重试无悬垂指针。
复跑 Widget 创作/slot 校验与相关通用回归；只使用 `cmake --build --preset build-debug` 编译。
证据目录 `F:/AiluEngine/TestArtifacts/player-delivery-authoring/asset-persistence/`；静态、构建、自动化和真实 Editor 结果分列。

### 验收结果 · 2026-11-28

来源 `d29eef3d` 加本次 dirty 实现及本地隔离 presets；Debug x64、VS 18 / MSVC 19.52 / SDK 10.0.26100。
证据 run：[总报告](F:/AiluEngine/TestArtifacts/player-delivery-authoring/asset-persistence/run-20261128-01/acceptance-summary.json)。

| 门槛 | 结果与证据 |
|---|---|
| Debug 编译链接 | package_player、AiluBuild、Editor、AssetPersistenceSmoke、WidgetAuthoringSmoke、WidgetAssetValidationSmoke、BuildAssetGraphSmoke、PackageBuilderSmoke、PackageVerificationSmoke PASS；[构建](F:/AiluEngine/TestArtifacts/player-delivery-authoring/asset-persistence/run-20261128-01/build-01.log)，追加导入测试仅增量构建 AssetPersistenceSmoke，见 build-audio-test.log。 |
| 通用 API 与失败恢复 | 67/67 PASS：Widget/Input/Script/Sprite 共用创建、非 Widget 原地登记、路径/类型/GUID 冲突、真实禁止 write/delete 共享句柄阻断文档/DB替换、旧字节/临时清理/无半登记、pending 失败重试与注销后 Finalize、重开身份/依赖、只读项目拒绝。[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/asset-persistence/run-20261128-01/generic-final/report.json)。 |
| 单输出导入 | 同一 report 包含真实 PCM WAV 元数据导入、重复请求保持来源/ImportSetting、锁 DB 失败无 owner/doc、修复重试与重开路径；允许复制的来源 sidecar 保留，不认证音频解码/播放。 |
| Widget 调用兼容 | 创作/保存/重开 76/76 与 slot/handler 41/41 PASS；[创作](F:/AiluEngine/TestArtifacts/player-delivery-authoring/asset-persistence/run-20261128-01/widget/report.json)、[校验](F:/AiluEngine/TestArtifacts/player-delivery-authoring/asset-persistence/run-20261128-01/widget-validation/report.json)。WidgetAuthoring 无 SaveAsset/SaveAssetDB/RegisterAsset/RegisterResource/registry 发布代码，路径/GUID 提交逻辑也已移除。 |
| 依赖图与打包回归 | BuildAssetGraphSmoke 正常退出，PackageBuilder Cook/Stage/manifest/旧包回滚 PASS；独立静态 Verify 76/76 PASS。[Builder](F:/AiluEngine/TestArtifacts/player-delivery-authoring/asset-persistence/run-20261128-01/package-builder/result.json)、[Verify](F:/AiluEngine/TestArtifacts/player-delivery-authoring/asset-persistence/run-20261128-01/package-verification/report.json)。 |
| 源码/隔离 | 差异、Python AST、新增 C++ 行宽、链接与 suite Check 通过；本地 presets 不提交。 |
| 补充真实 Editor 集成 | NotRun：三次经 wrapper 尝试均在启动 Editor 前被其它任务持有的 GPU/Desktop 共享锁拒绝；未绕过锁，未启动/终止其它任务进程。已准备 editor-runner.ps1 / editor-extra-types.py，M4 待资源释放后补验，不能写成已运行或双主题通过。 |

## M4 期间补充 · 2026-11-28

M3a 提交 `768662d4` 后，在同一独立分支的 M4 dirty 实现上补做真实 Editor：
[首次会话](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m4/run-20261128-01/editor-m3a-01/result.json)
通过七个 Widget 创建/两主题原生表单与 Play 六项断言；[Input/Script](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m4/run-20261128-01/editor-extra/report.json)
公开创建、重复 Input 不改 DB、NUL 脚本拒绝、URI/GUID 解析通过。
[第二次会话](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m4/run-20261128-01/editor-m3a-reopen-02/result.json)
与 [Input/Script 重开](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m4/run-20261128-01/editor-extra-reopen-02/report.json)
身份均保持；两个 Editor 会话均正常 exit 0，测试配置/源码布局已恢复。Light/Dark 模态表单图像审查通过，仅认证该创作流程；不是 M5 Player/普通输入验收。
该补验不回写或掩盖 M3a 提交时 NotRun 的冻结报告；M4 自身新窗口/profile 工作流另行验收。

## Known Follow-ups

保留总计划已有 M0 通用测试退出崩溃等未解决项，不以定向测试替代。真实磁盘满/关闭失败与跨多文件事务证据分别记录，不扩张保证。
M3a 额外真实 Editor 集成已在 M4 补验；M4 含 GUI 声明/依赖操作，必须保留其自身运行验收门槛。

## Outcomes

核心与调用迁移验收通过，Widget 已移除特殊持久化；通用修正已独立提交 `768662d4`，继续 M4。补充 Editor 集成已完成，不改变 M3 原有历史证据。

## Resume Protocol

读总 README、progress、本页及相关架构；核对同一 worktree 的 git diff。通过并独立提交后再恢复 M4。
