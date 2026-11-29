# 执行状态

## Current Milestone

M0 · 统一版本与构建身份，状态 **NotStarted**。2026-11-28 仅完成计划修订和源码静态核对，没有开始实施。

## Progress

| 阶段 | 状态 | 执行证据 |
|---|---|---|
| M0 统一版本与构建身份 | NotStarted | 待执行 |
| M1 配套交付 | NotStarted | 等待 M0 |
| M2 静态 Verify | NotStarted | 等待 M1 |
| M3 Widget 创作注册 | NotStarted | 等待 M2 |
| M4 正常资产依赖与动态补充 | NotStarted | 等待 M3 |
| M5 独立启动与正式包 E2E | NotStarted | 等待 M4 |

## Decision Log

- D01（保留并扩展）先建立版本/构建身份和可靠套件，再完善静态校验、创作与依赖闭包。
- D02（修订）资产登记和资源依赖分阶段验收；M3 管创建/登记，M4 管正常引用闭包。Widget 不因类型而必须列入 additionalAssets。
- D03（替代原结论）Verify 只做静态校验，不执行 EXE，不要求 GPU/桌面或首帧。启动 smoke 与普通输入 E2E 独立报告，在 M5 验收，不再以“完整 Verify”混合静态与运行成功。
- D04（2026-11-28）新增 M0。Engine/Editor/Player/AiluBuild 共用产品版本线，各自记录组件身份。版本号、revision、dirty 单独不足以证明配套；M1 以套件清单和最终摘要约束消费。
- D05（2026-11-28）项目已有 _engine_version，优先复用并定义历史语义；创建/保存来源与格式兼容分开。Plugin API、Shader ABI、资产/场景格式等局部版本保持独立。
- D06（2026-11-28）M4 优先场景 HUD、脚本组件资源属性和 ScriptAsset 持久依赖，复用 Header.Dependencies。additionalAssets 只补充普通引用未覆盖的内容；不通过全量收集项目资产掩盖漏边。
- D07（2026-11-28）修正遇到任意 ScriptAsset 就认定缺少动态依赖的规则。明确旧脚本未知、显式闭合、真正动态引用的声明状态；通用 Lua 推导不在范围内。

## Surprises & Discoveries

- PackageManifest 根据邻目录 Engine_d.dll 存在性选择 DLL；Engine post-build 可单独覆盖 Player bin。package_player 已按 target 取文件。现状是风险线索，历史混配产生原因仍未确认。
- Editor 会话和 ProjectTemplate 的版本硬编码为 0.1.0；ProjectDescriptor 已有 _engine_version。现有 BuildInfo 的 buildId 属于打包任务，不是组件的共同构建身份。
- Asset Browser 已经 ResourceMgr 创建保存 Widget，BuildWindow 已提供额外根选择器；AI 自动化未覆盖 Widget，实验手写数据库不能证明 GUI 没有入口。
- 收集器已有场景 HUD、脚本组件 GUID 属性、Header.Dependencies 和 Widget→纹理；实验 Lua 字符串引用没有对应持久边。
- ScriptAssetHandler 保存时重建 Header，ScriptAsset 当前只保存 source_file；需检查对象、文档、handler、重载和依赖发布，不能只手改 Header。
- DYNAMIC_REF_NOT_DECLARED 对任何 ScriptAsset 都产生，strict/Release 为错误；即使资产收齐也不自动消除诊断，M4 需修正契约。
- 旧 ready 日志、复用捕获目录和冻结遗漏的工具/SDK 信息会污染证据，保持每次独立 run 身份与清单。

## Validation

2026-11-28 计划修订已核对构建入口、部署脚本、版本输出、项目字段、ScriptAsset 保存路径、依赖收集和历史报告。8 份计划文件的 47 个相对链接均可解析，必需的 16 类章节、M0→M5 前置顺序和六阶段 NotStarted 状态检查通过；无冲突标记、尾随空白或编码替换字符，保留 UTF-8/CRLF。计划目录原为 untracked，已与本次修改前的内存快照逐文件核对，未以空的 tracked diff 冒充文档检查。没有运行代码测试、构建或应用验收。

实施后各阶段追加日期、HEAD/dirty 状态、环境、正负例、预期/实际结果、证据路径和遗留项。分开记录静态、构建、自动化和运行结果；M2 不因缺少图形设备而静态失败，M5 无运行证据则不得通过。

## Blockers

计划尚未实施，无已确认的实施阻塞。M5 需要可用图形/输入环境；缺失时保持该阶段未通过，不能以 M2 静态成功替代。

## Next Step

实施从 [M0](m0-version-build-identity.md) 开始：确定产品版本源、组件身份字段和项目旧字段语义，复核现有产物与源码后集中修改、执行定向检查和 build-debug。M0 通过后再进入 M1。

## Outcomes

原五阶段计划修订为 M0–M5 六阶段：增加统一版本/身份，Verify 改为静态职责，Widget 优先正常依赖，启动/首帧集中到 M5 独立验收。没有修改实现或生成代码，历史成绩和运行证据不变。

## Resume Protocol

从 [README](README.md)、本页和 [M0](m0-version-build-identity.md) 恢复。每次交接更新 Current Milestone、验证结论和唯一 Next Step，不覆盖并行任务 dirty changes。
