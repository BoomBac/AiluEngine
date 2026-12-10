# M8 — current master implementation and necessary background validation

## Purpose / Scope / Non-goals

2026-12-09：用户明确放行 M7 并要求实现 M8，集中编译，仅必要后台测试，禁止前台测试。本报告区分实现、编译、CPU 回归与未测交付门槛。
不将 M6/M7 user release 写成 PASS，不运行前台 Editor/Player 或 UI 输入/截图，不提交或推送。

## Baseline / Relevant Files

- Branch `master`；starting HEAD `589402058fb40282d97507db31533059b11668f9`。
- Initial dirty: `FileAppender_log.txt` 和 `Engine/Res/ProjTemplate/rendering-showcase/Library/`，保留。
- Evidence root: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M8_20261209_01/`；baseline/ 保存初始 HEAD/status/patch。
- 相关代码：AssetDocument、EntitySerializer、Scene/SceneStreamingSystem、SceneStreamingAuthoring、ObjectDetail、SceneStreamingWindow、AutomationSceneStreamingService、SceneStreamingSmoke。

## Architecture Constraints / Implementation

持久 SceneStreamingBudget 与 runtime override 分离，旧字段缺失保留默认值。组可选择 scene 默认距离，既有组仍使用显式距离。
SceneMgr 仍是唯一 scheduler owner，AssetSystem 仍是唯一加载/驻留权威；没有新缓存、线程池或 worker ECS mutation。
共享 Editor authoring service 复用 document capture、group index、bounds bake/validation；UI/Agent 使用既有 Undo 路径。
面板低频读取值快照；manual token 仅释放本 owner demand。来源 freeze 保留 host 更新，使用 instance/lifetime/revision 校验清理。
部分 streaming runtime 被共同 capture 入口拒绝，不能成为完整 authoring Scene 的保存源。

## Current Milestone / Progress / Decision Log

M8 IN PROGRESS。M7 USER RELEASED WITH GAPS；M6 的原 GBV device hung/视觉/完整交付缺口与 M7 GPU/渲染/固定路径性能缺口继续保留。
本轮只合并必要代码后集中构建，执行改动直接相关后台 smoke，不重复未改变的已通过完整矩阵。

## Validation

**实现、Debug 构建及必要后台 CPU 子集 PASS；M8 完整验收仍未完成。**

| Layer | Actual result / evidence |
| --- | --- |
| Source / diff | git diff --check PASS；final source identity 与运行后比较无漂移；保留初始日志 patch 和 Library |
| Default products | build-debug-02.log exit 0；ALL_BUILD + two streaming smokes + BuildGraph；实际包含 Engine/Editor，Player/AiluBuild 的 CMake EXCLUDE_FROM_ALL 不由 ALL_BUILD 构建 |
| Explicit delivery targets | build-debug-03.log exit 0；显式 Player/AiluBuild 与两项修正后的 smoke |
| Final focused builds | build-debug-04.log 仅补编核心 smoke；build-debug-05-editor-refresh.log 仅增量 Editor；均 exit 0 |
| SceneStreamingSmoke | background-03/：exit 0，337 checks；含 2048 实体预算与 20 轮实际 ECS load/unload |
| SceneStreamingAutomationSmoke | background-02/：exit 0，42 checks；实际 registry 调用 authoring/Undo/Redo/save/reopen/bounds、session owner、timeout、Loaded readiness、source owner、scene switch |
| BuildAssetGraphSmoke | background-01/：exit 0；实际 CPU closure/diagnostics/deterministic reports |
| Final aggregate / identity | background-03/summary.json 和 final-validation.json PASS；Editor/Player/Test/Engine 的 Engine_d.dll 一致；source/binary drift 0 |

最终轮次只运行未通过的核心 smoke。Automation 和 BuildGraph 的 PASS 在核对 Engine/对应 EXE 哈希完全一致后复用，未重复执行未改变且已通过的检查。
本轮全部原生测试使用 CREATE_NO_WINDOW 和独立 F 盘 cwd；未创建 Window/Application/graphics device。

### Build / test repairs retained

- build-debug-01.log 在 CMake Generate、进入编译前因新面板 generated header 缺失失败。已有 AiluHeadTool 正常生成后恢复；codegen-bootstrap.log exit 0，未手改 generated。
- background-01 core：新增值快照用例向原空依赖组放入未注册随机 GUID，真实 loader 正确失败；去除无效依赖并保留原空依赖阶段断言。
- background-01 Automation：超时用例请求已 Loaded 的组，正确返回 Ready；把未就绪超时用例移到 owner integration 前，仍要求仅释放其自身 demand。
- background-02 core：新 source override 用例已消耗一次 scan，后续 Tick(0) 不应再次触发扫描；推进配置的 scan interval，保持调度器节流和边界断言不变。
- 初轮身份脚本包含非当前 preset 的旧 Player 输出路径，导致 DLL 比较为 false；最终只检查 CMake 当前实际输出路径，旧二进制未覆盖/删除。
- 最终源码审查补齐 Inspector Undo/Redo/Agent 编辑后的局部刷新与主题更新，保护输入焦点，不重建其他组件；仅增量编译 Editor，UI 输入/视觉仍未运行。

## Surprises & Discoveries

- 共用 authoring 预校验必须与 runtime 一致：Distance 的 unload distance 必须严格大于 load distance。
- debug override 必须与 host source 分开，旧 panel/session 清理不能移除另一个 owner 的更新。
- 新组/预算 metadata 需要正常 AiluHeadTool 生成链，禁止手改 generated 文件。
- 当前 AHT 对新面板的 final 声明未生成 DockWindow 基类 metadata；移除新面板非必需的 final 后通过正常生成链获得正确基类，未修改 generator；证据 codegen-panel-base.log。

## Known Follow-ups / Outcomes / Resume Protocol

未运行：B1 Light/Dark 视觉/输入、真实 GPU 退休/GBV、capture equivalence、固定路径 cold/hot DDC 性能对照、完整 strict package + actual Player 矩阵。
20 轮 CPU ECS 生命周期只证明其实际覆盖，不等于 20 轮 GPU payload/fence 回收。
已知 UI 边界：流送数值框聚焦时保护输入，Undo/Redo/Agent 改值后的显示刷新会延后到失焦；持久数据已更新，原生焦点/输入体验尚待用户验收。
Automation 使用显式 request/session release、场景实例失效清理和五分钟 TTL；当前 pipe caller 并非持久逻辑 session identity，未增加即时 disconnect 清理钩子。
实现和必要后台层完成，M8 仍 IN PROGRESS；保持计划 active。恢复读取 README/progress/m8、本报告与实际 source/binary 身份，不重复未改变且已通过的检查。
