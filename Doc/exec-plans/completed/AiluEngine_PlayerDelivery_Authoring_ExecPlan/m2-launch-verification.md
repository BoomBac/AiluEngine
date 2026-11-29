# M2 · 完善静态 Verify 职责与统一校验入口（P0）

**前置** M1 通过。**目标** build 内部候选校验、独立 AiluBuild verify 和 Editor Build 共用静态验证后端，能拒绝已知混配、损坏或缺件，不执行包内程序。本文件保留原名兼容链接，原“Verify 必须实际启动”要求已撤销。

## 职责边界

| 能力 | 所属与成功语义 |
|---|---|
| Verify | 结构/schema、静态依赖闭包、文件身份/摘要、配置/架构和可静态验证的导入。成功表示静态检查通过，运行结果为 not_run/Unverified。 |
| 独立启动 smoke | M5 中用明确测试动作运行包，核对场景、初始化、首帧和退出；单独报告，不改变 verify 成败。 |
| 普通输入 E2E | M5 验收键鼠、游戏循环和重开，不由启动成功推断。 |

发布任务可显式要求三层中的若干项；默认 build/verify 不隐式建窗、执行脚本或强制绑定图形环境。静态成功的包可能在某机器上初始化失败，这是运行验收要发现的另一类结果。

## 实施步骤

1. 收敛 BuildPipeline 的 verify 分支、PackageManifest Stage 后提交前检查及 Editor 共用的后端，复用 M1 套件检查。既有包 BuildInfo、资产 manifest 和组件构建元数据各自有明确 schema/缺字段规则；Stage 对候选最终字节静态校验通过后才能提交。
2. 静态检查 manifest 路径边界、文件完整性/摘要、启动场景在包内且类型正确、必需静态引用均在闭包、运行时支持文件和确切 Player/Engine 身份、配置/架构及必需导入。替换现有“包内任意 .exe 即视为存在 Player”的宽松条件。独立 verify 只依赖包及其静态元数据，不读源工程/开发 DLL，也不加载待检 DLL 来查询版本。
3. 保留 CLI/Editor 报告兼容范围，区分结构完整性、套件配套、静态依赖结果；若增加运行状态字段，静态命令固定为 not_run，不伪造 ready/首帧。错误码指向具体文件、期望/实际身份、缺失依赖和符号。旧包来源未知与明确损坏分别诊断，不把缺元数据静默当作新版可信套件。
4. 独立 verify 不修改受检包；默认报告放包外，显式报告路径不得覆盖包内有效载荷/元数据。取消、失败和只读目录保持原字节。保留工具既有参数并记录必要兼容变化；启动 smoke 的实际执行与运行产物隔离在 M5 实现/验收。

## Acceptance Criteria

- **无图形环境正例**：仅以套件和包文件完成校验，无 Editor、GPU、窗口或桌面会话要求；build 内候选检查、独立 verify 与 Editor 后端对相同字节一致。不创建 Player 子进程或执行包内脚本。
- **反例与恢复**：M1 冻结坏包/替换样例、缺指定 EXE/DLL、仅放无关 EXE、错误架构/配置、损坏摘要、缺启动场景/必需依赖分别失败；候选失败不替换旧包，修复后重试成功。
- **证据与边界**：旧 ready 日志/PNG 不参与静态成功判定；只读包可验且字节不变。结构/配套/依赖和运行未验状态清晰，静态通过不显示“已启动”或“可玩”。
- **兼容与回归**：旧 schema 的读取/来源未知诊断、CLI/Editor 调用者、PackageBuilder 与定向 smoke 回归及 build-debug 通过。M2 不要求实际进程或首帧证据；这些只在 M5 签收。

**交接** progress 记录统一静态接口、报告语义、兼容结果和正负例，随后进入 M3。图形环境缺失不阻止完成本阶段。

## 实施结果 · 2026-11-28

状态 **Accepted**。受测来源为 M1 提交 `f0eba35c` 加本次 M2 dirty 实现，沿用隔离 Debug x64 / VS 18 / MSVC 19.52 / SDK 10.0.26100。
长期接口与兼容语义见 [build-identity](../../../architecture/build-identity.md)，总报告见 [acceptance-summary](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/acceptance-summary.json)。

- 统一 `PackageVerifier::Verify`：候选提交前、CLI Verify 和 `Editor/BuildPipeline/BuildVerification` 适配器使用同一后端。
- 三项静态结果为 structure/runtimeSuite/staticDependencies，另有 success/canceled、确切 Player 路径、suiteId 和计数；runtime 固定 `not_run`。
- 校验包元数据/schema、路径/摘要、启动 Scene、M1 套件配套，以及复用 typed/Header 提取的必需引用闭包、sub-asset owner、runtime support/sidecar。
- 候选失败在旧包替换前返回；成功后将检查结果中的 Player 路径映射到发布目录，不在提交后另走一份重复校验。
- 默认报告移至包外 sibling `<package>.verify-reports`；显式包内/别名/hardlink/ADS 输出拒绝，派生日志路径同样受保护。
- CLI 在日志初始化前规范化输入并调整自身 cwd，受检包不会因调用时 cwd 位于包内而新增日志；报告 IO 失败不返回成功。
- Editor 不再扫描任意 EXE；缺少新验证字段的旧报告不被当作可信启动结果，现有显式 Build and Run 保留。未改控件、主题或几何。

## Validation evidence

| 门槛 | 结果与原始证据 |
|---|---|
| Debug 编译链接 | package_player、AiluBuild、PackageBuilderSmoke、PackageVerificationSmoke、RuntimeSuiteSmoke、Editor PASS。[主构建](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/build-01.log)；日志保护与最终源码位置的增量构建另见同 run 的 build-cli-02.log / build-source-placement.log。 |
| 统一静态 API | 76/76 PASS：候选结果与独立验证、CLI/Engine Pipeline/Editor adapter 对相同字节一致；缺指定 Player/Engine、无关 EXE、错误架构/配置、损坏/越界路径、启动 GUID/类型、摘要自洽但缺 Header/Scene 必需引用、sub-asset owner、未知旧来源分别拒绝，恢复后成功。[最终 report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/package-verification-final/report.json)。 |
| 候选与 M1 回归 | PackageBuilder 原 Cook/PSO/缓存/全树旧包保持及修复恢复 PASS，新候选 verification 与独立后端一致；M1 RuntimeSuiteSmoke 34/34 PASS。[PackageBuilder](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/package-builder/result.json)、[M1 回归](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/runtime-suite-regression/report.json)。 |
| CLI 真只读 | 51/51 检查、11 次 CLI 调用 PASS：包内 cwd 默认报告外置、显式包内/metadata/EXE/新文件、hardlink/junction、派生日志 hardlink 拒绝；损坏/恢复和真实 Deny-Write ACL 只读目录均保持原字节，ACL 已 finally 恢复。[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/cli/report.json)。 |
| 源工程隔离 | 在本任务私有夹具中临时隐藏 descriptor、Assets、Config、Library、EngineRes 后执行正例/API/CLI验收，成功且五项源路径已恢复；未操作真实主工作区项目。[source isolation](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/source-isolation.json)。 |
| 兼容/宿主独立 | 已有 M1 合法包静态通过，受检 Engine 与宿主 Engine SHA 不同；冻结坏包/旧 rebuilt 包结构可读、来源 unknown、exit 4，三者原字节不变。[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/legacy-verify/report.json)。 |
| 其他边界 | 相对 --package/--report 从包内 cwd 执行 PASS；扩展 drive 报告路径被既有策略拒绝、包内新增文件为零。[相对路径](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/relative-cli/report.json)、[扩展路径](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2/run-20261128-01/windows-prefix/report.json)。 |
| 证据语义 | 取消、失败、文件只读和旧 ready/PNG 均有静态原字节证据；运行结果始终 not_run。没有启动受检 Player、执行包内脚本、初始化 Editor GUI、做双主题/原生输入视觉验收或捕获首帧；这些不属于本阶段门槛。 |

静态契约/只读 review、PowerShell Parser、`git diff --check` 与并行隔离 Check 均通过。后续 M3 尚未开始，不合并主分支。
