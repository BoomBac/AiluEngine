# 执行状态

## Current Milestone

M0 · 统一版本与构建身份，状态 **Accepted**。2026-11-28 已完成实现、Debug 编译链接及下列定向验收。M1 尚未开始。

- Branch: `codex/ai-peripheral/ai-peripheral-wave3-edab2647/player-delivery`。
- Worktree: `F:/AiluEngine/Parallel/ai-peripheral-wave3-edab2647/worktrees/player-delivery`。
- Base: `edab2647b7d00a467e8dfcad38e136119fa9c3f0`；只复制协调者未提交的本计划，未复制其他业务 dirty changes。
- Environment: `Scripts/Parallel/README.md` 的隔离工具与同基线 suite；独立 build/artifacts/generated/config，复用 suite 只读 SDK。
- 本任务不是 S1–S7；其协议中的外围 Write Allowlist 不套用于用户已授权的本核心计划，实现边界以本 README 为准。

## Progress

| 阶段 | 状态 | 执行证据 |
|---|---|---|
| M0 统一版本与构建身份 | Accepted | 26 项生成器/归档模块检查、9 项真实增量检查、四组件静态/CLI、项目/模板/独立会话 smoke PASS |
| M1 配套交付 | NotStarted | M0 前置已满足，下一阶段 |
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
- D08（2026-11-28）产品开发线为 `0.1.0-dev`，唯一来源 `Scripts/cmake/ProductVersion.cmake`。四组件分别生成私有 CPP/RC；不使用时间戳公共头。
- D09（2026-11-28）schema 1 静态读取路径为 PE `AILU_BUILD_IDENTITY` / `RT_RCDATA=10`，而非邻目录 sidecar。`buildId` 仅摘要来源字段；M1 仍须生成最终文件摘要及套件约束。
- D10（2026-11-28）复用 `_engine_version` 表示既有/最后成功保存来源，仅新增可选 `_created_engine_version`。旧项目创建来源保持 unknown；产品版本差异仅诊断。
- D11（2026-11-28）M0 采用独立 `AutomationSessionSmoke` 验证实际 Session API。较宽通用测试退出崩溃保留为未解决 follow-up，不以断言 PASS 冒充进程 PASS。

## Surprises & Discoveries

- PackageManifest 根据邻目录 Engine_d.dll 存在性选择 DLL；Engine post-build 可单独覆盖 Player bin。package_player 已按 target 取文件。现状是风险线索，历史混配产生原因仍未确认。
- Editor 会话和 ProjectTemplate 的版本硬编码为 0.1.0；ProjectDescriptor 已有 _engine_version。现有 BuildInfo 的 buildId 属于打包任务，不是组件的共同构建身份。
- Asset Browser 已经 ResourceMgr 创建保存 Widget，BuildWindow 已提供额外根选择器；AI 自动化未覆盖 Widget，实验手写数据库不能证明 GUI 没有入口。
- 收集器已有场景 HUD、脚本组件 GUID 属性、Header.Dependencies 和 Widget→纹理；实验 Lua 字符串引用没有对应持久边。
- ScriptAssetHandler 保存时重建 Header，ScriptAsset 当前只保存 source_file；需检查对象、文档、handler、重载和依赖发布，不能只手改 Header。
- DYNAMIC_REF_NOT_DECLARED 对任何 ScriptAsset 都产生，strict/Release 为错误；即使资产收齐也不自动消除诊断，M4 需修正契约。
- 旧 ready 日志、复用捕获目录和冻结遗漏的工具/SDK 信息会污染证据，保持每次独立 run 身份与清单。
- 反射生成器不支持 `APROPERTY()` 和字段之间插注释；首次构建因此失败，已将注释放到标记前并正常 codegen，最终生成 diff 仅新增创建来源属性。
- `JsonArchive` 原先忽略 `Accept`、文件写入及关闭失败，且把指针大小用作流缓冲区长度。M0 已修正两条保存路径，并覆盖 NaN 序列化失败与句柄关闭。
- 新隔离 test bin 未附带全部外部运行依赖，首轮出现 `0xC0000135`。验收 runner 显式使用当前 suite 的只读 DXC/FBX 和本 worktree PIX 路径，不借用其他任务二进制。
- `Test --automation-security-tests` 的断言全过后发生 `0xC0000005`；临时 transport-only 入口也重现，已移除该临时入口。没有证明是基线故障，也未定位根因。

## Validation

2026-11-28 计划修订已核对构建入口、部署脚本、版本输出、项目字段、ScriptAsset 保存路径、依赖收集和历史报告。8 份计划文件的 47 个相对链接均可解析，必需的 16 类章节、M0→M5 前置顺序和六阶段 NotStarted 状态检查通过；无冲突标记、尾随空白或编码替换字符，保留 UTF-8/CRLF。计划目录原为 untracked，已与本次修改前的内存快照逐文件核对，未以空的 tracked diff 冒充文档检查。没有运行代码测试、构建或应用验收。

实施后各阶段追加日期、HEAD/dirty 状态、环境、正负例、预期/实际结果、证据路径和遗留项。分开记录静态、构建、自动化和运行结果；M2 不因缺少图形设备而静态失败，M5 无运行证据则不得通过。

### M0 · 2026-11-28 implementation acceptance

源码/静态：`git diff --check` PASS；隔离环境 Check PASS。构建来源为上述基线加本分支 dirty 实现，嵌入元数据如实记录 base revision 和 dirty=true；不是 clean 发布套件。
构建环境为 VS 18 2026 / MSVC 19.52.37025 / v145、Windows SDK 10.0.26100、Debug x64，实际 CRT `MultiThreadedDebugDLL`。

| 层级 | 结果与证据 |
|---|---|
| 生成器/无 Git 模块 | 26/26 PASS；[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m0/generator-20261128-101458-e0ed3e42/report.json)。复制生产生成器和 API 到无 `.git` fixture，经 debug/build-debug 实际编译 CPP/RC 并运行，来源 unknown；非整引擎归档构建认证。 |
| Debug 编译链接 | Engine、Editor、Player、AiluBuild、AutomationSessionSmoke、ProjectVersionSmoke、LauncherProjectTemplateSmoke、Test 全部 PASS；[最终 build 日志](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave3-edab2647/player-delivery/reports/m0-build-03.log)。 |
| 静态 PE 与 CLI | 四组件 PE 身份、数字/字符串 VERSIONINFO PASS；三 EXE 两种版本查询均正常退出，self 与实际 Engine 对照 PASS；[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m0/acceptance-20261128-05/identity/report.json)。静态读取不执行 DllMain；CLI 不初始化图形应用。 |
| 项目/模板/独立会话 | 三 smoke 正常退出 PASS；[总报告](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m0/acceptance-20261128-05/report.json)。覆盖缺字段/空值/旧 0.1.0/版本不同、打开不写、保存/重载、失败不更新来源、模板/公共新建；会话真实身份无损往返、非法值拒绝且旧文件保持。 |
| 实际增量 | 9/9 PASS；[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m0/incremental-20261128-02/report.json)。无变化重建保持 585 个 Engine/Editor 对象文件时间与 Engine/Player 二进制；临时将唯一产品 patch 改为 1，仅重建 Engine 后读取 0.1.1-dev，旧 Player 身份及字节不变，普通源不重编；最终还原 0.1.0-dev。 |
| 较宽通用回归 | FAIL：core 11、transport 7、command 6、AI 3 条断言均 PASS 后退出 `0xC0000005`；[原日志](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m0/acceptance-20261128-02/automation-session.log)。不宣称通用测试通过；独立 Session smoke 是本阶段实际通过的定向门槛。 |
| 图形/可玩性 | NotRun：M0 未启动完整 Editor/Player、未捕获首帧、未做 GUI/普通输入验收；保留为 M5 门槛。 |

## Blockers

M0 定向门槛无阻塞。较宽通用测试退出崩溃根因待查，不能将其记录为 PASS；真实磁盘满/关闭失败注入未覆盖。
项目 settings 与 descriptor 保存仍非原子事务。M5 需要可用图形/输入环境；不能以 M2 静态成功替代。

## Next Step

进入 [M1](m1-paired-runtime.md)：在本隔离分支复用 M0 的 PE schema，先定义链接完成后的套件清单/最终摘要与生产入口，再修复运行时消费、混配拒绝及旧包保留；不要只比较 productVersion/buildId。

## Outcomes

M0 已实现并独立签收，长期契约见 [build-identity](../../../architecture/build-identity.md)。保留已有 Plugin API、Shader ABI、Project/Scene/Asset format 和 Cook 版本；没有用产品版本代替兼容判定。
本分支未合并或推送，协调者原有 dirty changes 未复制或改写。M1–M5 仍未实施，历史游戏运行成绩不因 M0 更新。

## Resume Protocol

从 [README](README.md)、本页和 [M1](m1-paired-runtime.md) 恢复；需要接口细节时读取 [build-identity](../../../architecture/build-identity.md)。
使用上述 worktree 和 suite/task，避免误回主 checkout。CMakePresets.json 的 bridge 改动与 CMakeUserPresets.json 是本地隔离环境，不提交。
每次交接更新 Current Milestone、验证结论和唯一 Next Step，不覆盖并行任务 dirty changes。
