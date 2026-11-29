# AiluEngine · 统一版本、Player 配套交付与资产依赖创作

## Current Milestone / Outcomes

M0–M5 与 M3a 已独立验收，M5于2026-11-29 **Accepted**，包含用户反馈后的三尺寸UI覆盖/鼠标命中复验，目录归档。正式Player通过独立启动/有效帧/正常退出与真实SendInput的90秒胜利、生命归零失败及各自同进程重开。
[最终分层记录](progress.md)、[M5明细](m5-packaged-e2e.md)和[复演说明](../../../../Test/PlayerDeliveryAcceptance.md)区分静态、运行、图像与普通输入。
当前独立分支交付，不合并主分支；保留Windows间歇提交拒绝未定位及Release/跨构建ABI等已记录边界。

## Purpose

建立 Engine、Editor、Player、AiluBuild 共用的产品版本源和可追溯构建身份，让打包工具静态拒绝运行时混配。打通从空项目创建并登记 Widget、通过正常资产引用收集依赖、Cook 到正式 Player 的公开路径。静态 Verify、独立启动 smoke 和普通输入 E2E 分别报告结果。

## Scope

Windows x64 官方 Engine、Editor、Player、AiluBuild 的版本输出、Windows 文件版本资源、项目版本记录、运行时套件、静态包校验、Widget 创作/登记和脚本资源依赖。使用 Neon Survivor 两轮归档作为回归基线。任务跨构建、项目、资产和工具子系统，保留拆分目录，采用 M0–M5 与 M3a 修正阶段的顺序里程碑；M0、M1、M2 为 P0。

## Non-goals

实施不包含重做游戏、替换 C++ ABI、承诺跨构建二进制兼容、自动升级器、多版本引擎安装管理、另建资产数据库、通用 Lua 路径推导、重写 Cook 或全平台发布系统。首轮玩法平衡、音效和视觉评分不作为本计划门槛。

## Architecture Constraints

- 版本元数据由构建层生产，Engine 提供自身身份，Editor/Player/工具区分各自编译身份、所需与实际 Engine。Engine 不依赖 Editor，不新增长期全局版本服务。
- 产品版本、组件构建身份、运行时配套记录、格式/API 版本分别管理。相同产品版本或 Git revision 不证明二进制配套；Plugin API、Shader ABI、资产/场景格式和 importer/artifact 版本继续按各自契约演进。
- CMake target 负责完整套件的生产，BuildPipeline 消费套件、收集、Cook、Stage、静态 Verify 和提交；沿用候选目录与旧包回滚边界。Verify 不启动 EXE，不要求 GPU、桌面会话或游戏脚本执行，也不依赖 Editor 运行。
- Widget 经场景引用、脚本组件资产属性或持久依赖边递归进入包。沿 ResourceMgr/handler 创建保存，沿既有 GUID 与依赖表示收集；additionalAssets 只补充无法由普通引用闭合的运行时内容。实例 ownership 仍由 GameUIService 管理。
- 新增字段先定义旧数据缺失语义、读写兼容、迁移与失败传播；反射结构通过正常 codegen 更新，不手改生成文件。项目来源版本不代替文件格式兼容判定，不在打开工程时隐式重存资产。
- 涉及 Editor UI 时先读 [UI 设计系统](../../../architecture/ui-design-system.md)、[布局约定](../../../architecture/ui-layout.md)，覆盖 B1 Light/Dark 与原生输入，按 [Editor 视觉验证](../../../editor-theme-visual-validation.md) 留证。

## Baseline

基线提交 edab2647b7d00a467e8dfcad38e136119fa9c3f0。2026-11-28 修订时存在其他任务的 dirty changes；实施前重新记录实际 HEAD 和相关 diff。

| 已核对的事实 | 对计划的影响 |
|---|---|
| Editor 会话与 ProjectTemplate 项目版本写死 0.1.0；ProjectDescriptor 已有 _engine_version；包 BuildInfo 主要记录打包任务 ID。Editor.rc 目前仅含图标。 | M0 统一版本源，复用项目字段，区分打包 ID 与组件身份。 |
| 原包 Cook、Stage、Verify 全过，Player 建窗前以 0xC0000139 退出；66 个 Engine 导入缺 5 个，官方重建配对的 149 个导入无缺失。历史混配来源未知。 | M1 约束套件生产/消费，M2 做静态校验，运行测试单列。 |
| PackageManifest 按邻目录存在性选择 Engine_d.dll/Engine.dll；Engine post-build 可单独覆盖 Player bin 的 DLL；package_player 已按 target 取文件。 | 区分开发 bin 与发布套件，覆盖增量构建和替换；风险线索不直接作为历史归因。 |
| 手写的五个 Widget 可按路径加载，但 Collect 报五条 MISSING_GUID；手改数据库与 additionalAssets 后 Cook 29 项成功；首次 Play 还有错误 Button child slot。 | M3 验证登记与控件树，M4 优先正常引用闭包，不要求每个 Widget 添加 profile 根。 |
| 本轮 Lua 以字符串路径加载 Widget/Input，Scene HUD 引用和 ScriptAsset Header 依赖均为空；收集器已有 Scene HUD、脚本组件 GUID 属性、Header 依赖和 Widget 纹理收集。 | 复用正常依赖图，补齐声明、持久化和诊断入口。 |
| ScriptAssetHandler 保存时重建 Header；收集器遇到任意 ScriptAsset 都发 DYNAMIC_REF_NOT_DECLARED，strict/Release 下为错误。 | M4 验证保存不丢依赖，修正无条件诊断并定义未知动态引用策略。 |
| 正常重建 Player 证实 Main/Lua 初始化，菜单图来自另一场诊断运行；90 秒胜败、重开和暂停/升级冻结验证在 Editor 完成。 | M5 补齐独立启动 smoke 和正式包普通输入；静态 Verify 不宣称可玩。 |

首轮见[开发阻力](F:/AiluEngine/AiluBenchmark/NeonSurvivor/runs/baseline_001/report/FRICTION_REPORT.md)，复跑见[独立复核](F:/AiluEngine/AiluBenchmark/NeonSurvivor/runs/standard_002/review/REVIEW.md)、[首次 Collect 失败](F:/AiluEngine/AiluBenchmark/NeonSurvivor/runs/standard_002/ailu/logs/cook_first.json)和[二进制对照](F:/AiluEngine/AiluBenchmark/NeonSurvivor/runs/standard_002/ailu/logs/player_abi.json)。冻结遗漏 AiluBuild 和 Jolt Git 身份属于环境问题，保留恢复记录。

## Target Outcome

开发者能辨识产品版本、实际组件构建和项目保存来源；打包工具仅接受有据可查的配套运行时，拒绝已知错配并保留旧成品。空项目经公开入口创建/登记 Widget，资源引用随使用者持久化，从场景递归形成包闭包，常规页面不需逐项维护 additionalAssets。静态校验可独立在无图形环境运行；另在有图形/输入环境下验收包启动、首帧和游戏循环。

## Relevant Files

| 职责 | 当前入口 |
|---|---|
| 版本与构建 | [根 CMake](../../../../CMakeLists.txt)、[Engine CMake](../../../../Engine/CMakeLists.txt)、[Editor CMake](../../../../Editor/CMakeLists.txt)、[Player CMake](../../../../Player/CMakeLists.txt)、[Editor 资源](../../../../Editor/Res/Editor.rc)、[Editor 会话](../../../../Editor/Src/EditorApp.cpp)、[AiluBuild](../../../../Tools/AiluBuild.cpp) |
| 项目版本 | [ProjectDescriptor](../../../../Engine/Inc/Project/ProjectDescriptor.h)、[项目读写](../../../../Engine/Src/Project/Project.cpp)、[项目模板](../../../../Engine/Src/Project/ProjectTemplate.cpp)、[项目浏览](../../../../Editor/Src/Launcher/ProjectBrowser.cpp) |
| 套件与校验 | [Engine 部署脚本](../../../../Engine/post_build_script.bat)、[包清单](../../../../Engine/Src/BuildPipeline/PackageManifest.cpp)、[BuildPipeline](../../../../Engine/Src/BuildPipeline/BuildPipeline.cpp)、[运行时支持](../../../../Engine/Inc/BuildPipeline/RuntimeSupportFiles.h)、[打包 smoke](../../../../Test/PackageBuilderSmoke.cpp) |
| 资产创作与依赖 | [Asset Browser](../../../../Editor/Src/Widgets/AssetBrowserOperations.cpp)、[自动化创作](../../../../Editor/Src/Automation/AutomationContentService.cpp)、[Build 窗口](../../../../Editor/Src/Widgets/BuildWindow.cpp)、[ScriptAsset](../../../../Engine/Inc/Assets/ScriptAsset.h)、[资产文档](../../../../Engine/Inc/Assets/AssetDocument.h)、[handlers](../../../../Engine/Src/Assets/AssetHandlers.cpp)、[依赖图](../../../../Engine/Src/BuildPipeline/BuildAssetGraph.cpp)、[依赖图 smoke](../../../../Test/BuildAssetGraphSmoke.cpp) |
| 运行与架构 | [Player 入口](../../../../Player/Src/PlayerMain.cpp)、[PlayerApp](../../../../Player/Src/PlayerApp.cpp)、[资产](../../../architecture/asset-system.md)、[创作 API](../../../architecture/content-authoring.md)、[GameUI](../../../architecture/game-ui.md)、[插件](../../../architecture/plugin-system.md)、[E2E](../../../architecture/e2e-game-acceptance.md) |

复用[既有 BuildPipeline 状态](../../active/AiluEngine_BuildPipeline_ExecPlan/progress.md)和[GameUI 状态](../../active/AiluEngine_GameUI_ExecPlan/progress.md)中的测试与证据。运行时 DLL 裁剪、GUI/Release 验收及 GameUI 既有 smoke 的原验收状态由各自计划维护。

## Milestones

| 顺序 | 优先级 | 独立验收结果 |
|---|---|---|
| [M0 · 统一版本与构建身份](m0-version-build-identity.md) | P0 | 单一产品版本源；组件身份、文件属性、日志/CLI/会话及项目版本语义一致，旧数据可读取。 |
| [M1 · 配套运行时](m1-paired-runtime.md) | P0 | 正确套件可交付；混配、缺件、替换和污染目录在静态检查中被拒，旧包完整。 |
| [M2 · 静态 Verify](m2-launch-verification.md) | P0 | build 内校验、独立 verify、Editor 共用静态后端；不执行包内 EXE，报告静态成功和运行未验。 |
| [M3 · Widget 创作与注册](m3-widget-authoring.md) | P1 | GUI/自动化复用创建保存逻辑，五个 Widget 重开后可解析，非法 slot 有定位诊断。 |
| [M3a · 通用资产持久化收敛](m3a-asset-persistence.md) | 修正 | 创建/保存/登记走通用资产入口，移除 Widget 特殊持久化；独立验收提交后才进入 M4。 |
| [M4 · 源声明依赖与现有 Inspector](m4-dynamic-dependencies.md) | P1 | 从脚本 typed 变量自动派生依赖，复用 Inspector；Scene/Prefab 实例覆盖有独立 owner；additionalAssets 仅补充，不新增手工清单。 |
| [M5 · 独立启动与正式包 E2E](m5-packaged-e2e.md) | P1 | 干净目录复演公开路线，独立 smoke 验证正常启动/首帧，普通输入完成胜败和重开。 |

保留 M1–M5 文件名以兼容已有链接；M2、M4 的新职责以本表和文件正文为准。

## 全局规则

每次只实施当前阶段。实现、正负例、证据索引和 diff 核对完成并在 [progress.md](progress.md) 签收后再进入下一阶段。历史实验仅作基线。临时工程、日志与捕获统一写入 `F:/AiluEngine/TestArtifacts/player-delivery-authoring/<milestone>/<run-id>/`，不覆盖冻结实验。定向检查后集中使用 `cmake --build --preset build-debug` 编译链接。图像/时序验收遵循仓库 `.agents/skills/ailu-render-frame-validation/SKILL.md`。

分列源码/静态、构建、自动化、启动/首帧、图像分析和普通输入结果。M2 静态成功不要求运行证据，也不宣称包可运行；M5 启动 smoke 和 E2E 是独立运行门槛。发布流程可显式选择这些门槛，但不得将其隐式并入默认 verify。未执行项写明原因和 Unverified。

## Known Follow-ups

M0 额外记录：较宽 `Test --automation-security-tests` 在断言全过后 `0xC0000005` 退出，根因未定位，未证明基线同样失败；独立会话 API smoke 正常退出通过。
真实磁盘满/关闭失败注入和项目多文件保存事务未覆盖。详见 progress 的原始证据，不将未验证项记为通过。

跨构建 ABI 兼容矩阵、自动升级器、多版本安装管理、通用 Lua 依赖推导暂缓。首轮 UI-only 宿主 Esc/Layer 契约、无资产短音效示例、字体缓存容量、HUD 倒计时、pipe 重连和旧捕获文件选择分别跟踪，本计划不扩大这些专项。分发工具和锁版 SDK 的归档遗漏由环境清单跟踪。

## Resume Protocol


先读本页、[progress.md](progress.md)和进度指定的唯一 milestone，再定位源码及关联架构。仅在跨阶段修订计划等明确需要时读取其他 milestone。完成 M5 后将实际改变的长期契约同步到 architecture，记录结果并移入 completed。
