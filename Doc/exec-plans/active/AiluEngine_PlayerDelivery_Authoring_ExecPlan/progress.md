# 执行状态

## Current Milestone

M4 · 从脚本变量声明收集普通资产依赖，状态 **Accepted**。集中 Debug、CPU 交付/回归、双主题原生创作与源 IO、真实重开、图像审查及 GameUI 全部通过，提交当前独立分支；M5 未开始，不合并主分支。

- Branch: `codex/ai-peripheral/ai-peripheral-wave3-edab2647/player-delivery`。
- Worktree: `F:/AiluEngine/Parallel/ai-peripheral-wave3-edab2647/worktrees/player-delivery`。
- Base: `edab2647b7d00a467e8dfcad38e136119fa9c3f0`；只复制协调者未提交的本计划，未复制其他业务 dirty changes。
- Environment: `Scripts/Parallel/README.md` 的隔离工具与同基线 suite；独立 build/artifacts/generated/config，复用 suite 只读 SDK。
- 本任务不是 S1–S7；其协议中的外围 Write Allowlist 不套用于用户已授权的本核心计划，实现边界以本 README 为准。

## Progress

| 阶段 | 状态 | 执行证据 |
|---|---|---|
| M0 统一版本与构建身份 | Accepted | 26 项生成器/归档模块检查、9 项真实增量检查、四组件静态/CLI、项目/模板/独立会话 smoke PASS |
| M1 配套交付 | Accepted | 干净 Debug、34 项套件、16 项真实增量、PackageBuilder 回滚、冻结缺5项和5条CLI门槛 PASS |
| M2 静态 Verify | Accepted | Debug 构建、76 项统一静态、51 项 CLI 只读、34 项 M1 回归及 PackageBuilder PASS |
| M3 Widget 创作注册 | Accepted | Debug、41 项控件树、76 项创作、76 项 M2 回归、双主题原生创建、Play 6 项和重开 7 资产身份 PASS |
| M3a 通用资产持久化收敛 | Accepted | `768662d4`；Debug、通用67、Widget76/41、Graph/Builder/Verifier76 PASS；M4期间真实GUI/Play/重开补验PASS |
| M4 源声明依赖与现有 Inspector | Accepted | Debug；解析71/typed32/依赖43/Graph62/交付47；通用67/Widget76/41/Verify82/脚本13；双主题原生/IO/重开/图像/GameUI PASS |
| M5 独立启动与正式包 E2E | NotStarted | M4已通过，等待后续指令 |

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
- D12（2026-11-28）Player 私有身份生成显式等待 Engine 链接，并将该目标 DLL 的最终 SHA256 嵌入 `requiredEngine.binarySha256`；套件记录不能给旧 Player 重算出新的配套关系。
- D13（2026-11-28）官方 `package_player` 是发布套件唯一写入者，候选 sibling 经 Seal/Load 后才备份/提交；开发 bin 仍可更新，但不视为已封装套件。
- D14（2026-11-28）`RuntimeSuite.json` schema 1 声明八项最终文件及身份/配置，`suiteId` 与打包 `buildId` 分开。PackageBuilder 在 Cook 前和复制后复核；旧 manifest 的 `runtimeSuiteId` 可缺省读取为 unknown，正式交付拒绝 unknown。
- D15（2026-11-28）`PackageVerifier::Verify` 是候选提交前、CLI 和 Editor adapter 共用的只读静态后端；structure/runtimeSuite/staticDependencies 分项报告，runtime 固定 not_run。Editor 消费新报告中确切 Player 路径，不再扫描任意 EXE；旧报告不升级为静态验收证据。
- D16（2026-11-28）Verify 默认报告放包外 sibling，报告与派生日志都在日志初始化前检查路径、目录别名和硬链接；CLI 自身 cwd 移到包外。报告 IO 失败返回失败；候选验证失败保持旧成品，静态成功不替代 M5 运行验收。
- D17（2026-11-28）GUI 与 `asset.create kind=widget` 共用 Editor `WidgetAuthoring`；候选由既有 handler / SaveAssetDB(project,pending) 保存成功后才登记发布。避开 CreateAsset 待保存裸指针队列的失败回滚；无新数据库或 additionalAssets 副作用。
- D18（2026-11-28）现有合法文档显式原地登记，GUID 冲突拒绝，不复制或重分配身份。控件树/slot 在 Deserialize 和写盘前按真实 parent factory 校验，定位诊断覆盖 URI/文件、树位置与 actual/expected 类型；不改变资产格式版本。
- D19（2026-11-28）真实图像审查发现 Light 模态表单暗底，模态面板与 Light/Dark Popup 表单控件改用既有主题实色，状态颜色和几何保持，窗口遮罩/菜单模糊保留。M3 仅认证 Widget 工作流，不认证完整 B1、多 DPI 或 M5 Player/E2E。
- D20（2026-11-28）按用户修正插入 M3a：通用创建/保存/登记回到 ResourceMgr，WidgetAuthoring 只保留构造/校验/内容复用。原子单文件保存保留 handler 原路径上下文；普通 GUI/自动化及单输出导入共用提交，legacy 多输出/sidecar 不宣称全事务。M3a 核心定向门槛通过后独立提交再进入 M4；额外 Editor 集成因共享桌面锁未运行，随 M4 待资源释放补验。
- D21（2026-11-28，已撤回的未提交候选）独立窗口/GUI/API 编辑依赖及 unknown/closed/dynamic/scope 清单方案被 D23 替代；不属于当前接口或验收。
- D22（2026-11-28）保留 profile 原子文本 writer、package-required 策略与 derived owner 真实性检查；JsonArchive 读树不可直接作为输出。旧 bounded scope 清单随 D23 撤回。
- D23（2026-11-28，用户修订，优先于 D21 的创作入口）脚本资源引用应来自变量声明分析与现有资产属性 Inspector，不能新增独立资源窗口让用户重复维护。Header.Dependencies 为派生结果；当前 M4 未提交，旧候选验证不作为调整后方案的签收。现有 runtime 默认值求值会执行 Lua，需要独立无副作用分析入口。

- D24（2026-11-28）实例默认缓存新增 optional _is_override，缺字段 true 保留旧数据；新默认 false，实际 Inspector 修改 true，Graph 排除 false/orphan。构建/Inspector 不执行 Lua；LuaLS 正常生成 typed 引用参数。
- D25（2026-11-28）直接 module.field 才暴露 Inspector 属性；嵌套声明仍收资源边。工厂/保存/Graph/Verify 统一反射继承链匹配类型。
- D26（2026-11-28）真实锁与CRLF反例要求公开源读取无断言、二进制字节保持；源写入/回滚共用通用原子文本 writer，支持空源并同步清除旧边。
- D27（2026-11-28）Windows包目录提交仅对原生access/sharing/lock错误作每操作一秒有界重试；受控短暂锁成功、持续锁明确失败回滚。原始偶发占用者未捕获，不归因具体进程。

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
- 历史坏包和 rebuilt 好包的旧打包报告均 success=true；M1 独立静态复核分别为缺 5 项和缺 0 项。二者都缺新配套来源记录，当前正式 Verify 均报告 unknown，而非把旧成功升级为配套证明。
- AiluBuild 发起子构建时自身已加载 Test/bin 的 Engine DLL。子进程专用 `AILU_SKIP_TEST_ENGINE_DEPLOYMENT=1` 跳过该目录部署，避免覆盖运行中 DLL；不修改父进程/系统环境。
- 首轮配置负例在 Win32 UpdateResource/EndUpdateResource 夹具写入处失败；已改为原资源长度内覆盖真实 RCDATA，再通过静态 API 读回确认 Debug/Release 变化，生产拒绝条件未放宽。
- M2 review 发现仅保护报告路径仍可能经包外日志硬链接改写包；已在日志初始化前检查派生日志路径，专门反例通过且包内字节不变。
- 新增 Editor adapter 若置于 `Build/` 会被仓库全局 build 忽略规则隐藏；已放到 `Editor/Inc|Src/BuildPipeline/`，同步目标与 include，重编译并重跑 76 项检查通过。
- M3 的 Guid::IsValid 仅判断非空，元素 GUID 格式需显式检查；Win32 NUL/CON 等设备名也必须在写入前拒绝，避免出现没有真实文件的资产。
- CPU-only 测试宿主必须初始化 TimeMgr 和 Enum 元数据；缺失时分别触发断点及生成 `{}` 枚举夹具，不能冒充真实 Editor 文档。已修复并在真实 RPC 复核。
- chrome 包含被祖先裁切的菜单文字几何；原生 driver 必须滚动后核对可见矩形，Ctrl+A 保持人类按键时序。最终截图审查发现的问题已修复，未以交互断言 PASS 代替视觉通过。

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

### M1 · 2026-11-28 implementation acceptance

环境沿用 M0 的物理隔离 worktree/build/artifacts、VS 18 / MSVC 19.52 / Windows SDK 10.0.26100 / Debug x64。
本次受测来源为 `bc1a1be8` 加 M1 dirty 实现（本地隔离 presets 也使 checkout dirty）；组件身份如实保留来源，最终配套依赖受检文件 SHA256。
总证据为 [acceptance-summary.json](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/acceptance-summary.json)。

| 门槛 | 实际结果与证据 |
|---|---|
| 干净 Debug 构建 | `build-debug --target clean` 后重建 package_player、AiluBuild、PackageBuilderSmoke、RuntimeSuiteSmoke、Editor 全部 PASS；清理开发输出未改已发布记录。[构建报告](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/clean-build-report.json)、[日志](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/build-clean.log)。 |
| 静态正负例 | RuntimeSuiteSmoke 34/34 PASS：八文件/真实身份、缺件、污染邻目录、正确 Engine DLL 名、同产品/相同导出但字节被替换、重封装绕过拒绝、Debug/Release 身份混放、越界 PE。[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/runtime-suite-final/report.json)。 |
| PackageBuilder | 原 Cook/缓存/PSO/manifest 检查保留；缺记录/DLL/互操作头、Engine 替换和 Stage 后篡改均拒绝，失败前后旧成品全树 SHA256 相同；修复后请求成功且源记录未重写。[结果](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/package-builder/result.json)、[阶段日志](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/package-builder/smoke-progress.log)。 |
| 冻结历史样本 | 坏/好包复制到独立快照，逐文件 source-before/copy/source-after SHA256 相同；坏包精确复现旧记录的五个缺失符号，好包为零。原旧 Verify/build 与当前 unknown 诊断分别保留，不运行 Player。[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/historical/report.json)。 |
| 真实 Engine 增量 | 16/16 PASS：仅改 Engine 实现后产品和来源元数据不变但 DLL 字节改变；旧 Player 字节/身份及已发布套件全树不变。直接调用官方封装脚本拒绝混配且旧包不动；重建目标重新绑定、发布新 suiteId，普通 Player 源不重编，重复打包不引用旧记录。最后精确还原源码并发布有效套件。[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/incremental/report.json)。 |
| 工具依赖同步 | 增量恢复后 AiluRuntimeSuite 私有 Engine 与当前 link target 的 SHA256 相同。[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/tool-dependency-report.json)。 |
| 公开 CLI | 5/5 PASS：无记录输入 exit 3 + PROVENANCE_UNKNOWN；显式 `--no-build-player --player` build/verify、默认发起官方 target 的 build/verify 均 exit 0；报告区分 runtimeSuiteId/buildId。[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/cli-02/report.json)。首轮夹具输出目录超出项目 Build，既有边界正确拒绝；修正测试路径后通过。 |
| 生成器回归 | 27/27 PASS，含 Player 绑定摘要、无 Git 模块真实 CPP/RC 编译；[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1/run-20261128-01/generator/report.json)。 |
| 源码/运行边界 | `git diff --check`、隔离 Check 和接口只读 review PASS；未启动完整 Editor/Player、未捕获首帧或做图像/输入验收。仅签收 Debug 静态套件；没有实际 Release 构建认证或跨构建 C++ ABI 承诺。 |

### M2 · 2026-11-28 implementation acceptance

受测来源为 `f0eba35c` 加 M2 dirty 实现，沿用隔离 Debug x64 环境；本地 presets 仍只作环境配置。
`package_player`、AiluBuild、PackageBuilderSmoke、PackageVerificationSmoke、RuntimeSuiteSmoke、Editor 编译链接通过。
统一静态 76/76、CLI 只读/输出边界 51/51（11 次 CLI）、M1 套件回归 34/34 和 PackageBuilder 候选/回滚均 PASS。
正例在本任务私有源工程/Assets/Config/Library/EngineRes 临时不可用时仍通过，五项路径已恢复；合法 M1 包在宿主 DLL 不同情况下通过，冻结历史来源 unknown 与实际损坏分别报告。
源文件/路径 review、PowerShell Parser、`git diff --check` 和隔离 Check PASS；无 Player/Editor GUI/首帧运行认证。
完整接口、正负例及逐项证据见 [M2 验收记录](m2-launch-verification.md#validation-evidence) 和 [总报告](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/acceptance-summary.json)。

### M3 · 2026-11-28 implementation acceptance

来源 `7e066f6b` 加 M3 dirty 实现；沿用独立 Debug x64 环境。Editor 与两项新 smoke、M2 verifier regression 编译链接 PASS。
控件树/handler 41/41、共享创作持久化 76/76、M2 静态回归 76/76 PASS；错误 Button slot 提前定位、旧文件保持、修复重试和稳定 GUID 均有定向证据。
真实 Editor registry/RPC 创建五个 Widget，Light/Dark 原生创建各一个，Play 经实际 GameUIService 创建五个并通过 6/6 断言；正常 exit 0 后重开按 URI/GUID 验证七资产，第二次也 exit 0。
两套主题新建对话框已截图审查；仅认证本次工作流/可读性，不认证完整 B1、多 DPI、未捕获控件状态、Player 或普通输入游戏 E2E。
原主题/鼠标/窗口、测试配置/源码布局均已恢复，Main 场景与模板 SHA 一致，未保存临时场景内容。完整细节见 [M3](m3-widget-authoring.md#validation-evidence) 与 [总报告](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/acceptance-summary.json)。

### M3a · 2026-11-28 implementation acceptance

来源 `d29eef3d` 加本次 dirty 实现；Debug 编译通过，通用 API/持久化 67/67、Widget 76/76、控件树 41/41、Graph、PackageBuilder 和静态 Verify 76/76 PASS。
类型覆盖 Widget/Input/Script/Sprite 与单输出 Audio 元数据导入；真实文件锁阻断替换验证旧字节、无半登记与重试，重开 URI/GUID/依赖保持。Widget 无特殊提交代码。
本次未改变 UI 几何或公开请求 schema；额外真实 Editor 集成三次启动前等待其它任务持有的共享锁，状态 NotRun，不声称 GUI/播放通过。
完整保证边界和证据见 [M3a](m3a-asset-persistence.md#验收结果--2026-11-28)、[总报告](F:/AiluEngine/TestArtifacts/player-delivery-authoring/asset-persistence/run-20261128-01/acceptance-summary.json)。

### M4 · 2026-11-28 implementation acceptance

来源 `768662d4` 加 M4 dirty 实现；完整 Debug x64/codegen/package_player 通过，本地隔离 presets 不提交。共享源声明解析不执行 Lua，复用原生 Inspector；默认与实例 override 的 owner 分离，源编辑后重算依赖。
解析71、typed引用32、源持久化43、Graph62、完整交付47；通用67、Widget创作76、控件树41、原Graph、PackageBuilder、静态Verify82、脚本13/13和ScriptSmoke均通过。
真实双主题原生picker、源码刷新、顶层error不执行、空源清边/CRLF恢复、真实源读取锁/文档替换锁下字节与revision保持通过；正常退出后实际重开身份/值/flags保持，两次Editor均exit0。
六张Inspector状态图直接审查通过；真实GameUI typed Widget/Input创建、加载与销毁清理通过。正式Player首帧/游戏E2E仍为M5，不混作本轮运行证据。
目录提交真实150ms短暂锁恢复、持续锁1129ms后失败且旧包完整保持；原始间歇占用者未捕获，临时诊断已撤回。源码/AST/160列/62相对链接/diff/隔离Check通过，配置和测试触及的UI布局/材质字节已恢复。
逐层证据和范围见 [M4](m4-dynamic-dependencies.md#validation) 与 [总报告](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m4/source-declarations-20261128-01/acceptance-summary.json)。

## Blockers

M4 定向门槛无阻塞，真实重开/GameUI 已在共享锁空档完成；没有绕过其它任务占用。
M0 较宽通用测试退出崩溃根因待查，本轮未重跑也不将其记为 PASS；真实磁盘满/关闭失败注入未覆盖。
项目 settings 与 descriptor 保存仍非原子事务。M5 需要可用图形/输入环境；不能以 M2 静态成功替代。

## Next Step

保持当前独立分支，M4 按本次全部通过的证据独立提交；M5 等待后续指令，不自动开始，也不合并主分支。

## Outcomes

M0–M3 已实现并独立签收，M3a 核心通用流程修正已验收，长期契约见 [asset-system](../../../architecture/asset-system.md)、[build-identity](../../../architecture/build-identity.md)、[content-authoring](../../../architecture/content-authoring.md) 和 [game-ui](../../../architecture/game-ui.md)。保留已有 Plugin API、Shader ABI、Project/Scene/Asset format 和 Cook 版本；没有用产品版本代替兼容判定。
本分支未合并或推送，协调者原有 dirty changes 未复制或改写。M4 已签收、M5 未开始，历史游戏运行成绩不因创作与实例化验收更新。

## Resume Protocol

从 [README](README.md)、本页和 [M4](m4-dynamic-dependencies.md) 恢复；需要接口细节时读取对应 architecture。M3 资产/GUI/Play 夹具在上述 m3 run 下，交接路径见 M3 验收记录。
使用上述 worktree 和 suite/task，避免误回主 checkout。CMakePresets.json 的 bridge 改动与 CMakeUserPresets.json 是本地隔离环境，不提交。
每次交接更新 Current Milestone、验证结论和唯一 Next Step，不覆盖并行任务 dirty changes。
