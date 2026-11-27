# S6 构建发布外围工具交付报告

## Purpose / Scope / Target Outcome

S6 M0–M4 实现已完成。交付报表/历史/比较、原生构建前端修正、运行隔离、发布验证、portable归档、owner安装/升级/卸载、项目导出清单与离线crash bundle。
用户于2026-11-27明确“跳过交互验收，实现即可”；剩余原生输入/视觉为USER_SKIPPED，不以完成实现代替人工验收。

## Baseline / Architecture Constraints

- 冻结基线：`b1fc386c34d97d5f3a5db327aa6b3ac4a8182526`。
- 物理树：`F:/AiluEngine/Parallel/ai-peripheral-wave2-b1fc386c/worktrees/s6`；branch `codex/ai-peripheral/ai-peripheral-wave2-b1fc386c/s6`。
- 证据根：`F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s6`。
- 只在S6 allowlist提交；CMake preset桥、main_widget.json、核心/共享服务/Player/Manifest/LightTransport均未提交内容修改。
- main_widget.json测试前后2209 bytes，SHA256 `b06147a63e7af2707b799e11c6c66c534ffe5262336e4ec82563f15333f678b1`，保留基线字节。
- 权威Manifest/hash由原AiluBuild verify；工具只做外围预检/调用。Engine不依赖本工具。无全局安装、注册表、系统PATH、网络、崩溃handler或实际用户数据采集。

## Milestones / Current Milestone / Progress

| M | 提交 | 结果 |
|---|---|---|
| M0 | `7a6b0433` | CPU基线48 checks；真实WinForms collect与退出0 |
| M1 | `f325f829` | 29 checks、7 CLI、真实摘要/比较/坏JSON；独立历史/JSON+HTML |
| M2 | `8d2485f7` | 38 checks、Editor/Player Debug；真实GUI Build/dirty/parity/私有BuildRun，剩余交互USER_SKIPPED |
| M3 | `a44ddb16` | 最终13次CLI；移动包官方自动退出3帧/scene loaded/shutdown/exit0；视觉USER_SKIPPED |
| M4 | 与本报告同一提交 | 35项（17 CLI+18独立断言）；38报告回归、7 CLI；两工具ZIP |

当前状态：COMPLETE（用户调整后的实现Gate）。无自动merge/rebase/push；由维护者串行集成。

## Relevant Files / Actual Deliverables

- `Tools/ReleaseTools/`：.NET8独立CLI；BuildReports、PackageChecks、RunCopies、Distribution。
- `Tools/AiluBuildUI/`、两BuildWindow文件：前端saved snapshot选择、既有prebuilt参数、路径裁剪、取消/关闭生命周期、默认关闭的后台私有副本。
- `Test/ReleaseTools/`：基线、报告、真实包负例、移动Player、发布矩阵和交付runner。
- 完整操作：[maintainer-guide.md](maintainer-guide.md)；既有共享接入请求：[integration-request.md](integration-request.md)。

实际工具ZIP：

| 文件（相对证据根） | bytes | SHA256 |
|---|---:|---|
| `delivery/ReleaseTools-Debug-net8.0.zip` | 93366 | `EF0FA71528B42E0E241B4ED8BC5FED0DC4AF5D3BDDC7C6F5F657A32FEA881A38` |
| `delivery/AiluBuildUI-Debug-net8.0-windows.zip` | 90904 | `721F5EC8AA0FB200B77B648D9C7C792AA86FB02FFFC7F03863733F736D2F1652` |

ZIP包含exe/dll/deps/runtimeconfig及README，排除PDB/dev runtime配置；不含.NET系统安装。CLI需.NET8，UI需.NET8 WindowsDesktop。
verify/install/archive另需显式提供现有AiluBuild及其依赖；没有把Engine CLI伪装为已集成的依赖。
staged CLI --help退出0；最终UI ZIP启动按用户要求跳过。`delivery/delivery-manifest.json`有每份二进制hash。
真实Player portable zip位于`m4-distribution-04/portable 包.zip`，其entries逐条对SHA256 inventory验证；它是当前Debug fixture，不认证普通用户Release部署。

## Validation / Evidence Layers

| 层级 | 实际证据 | 结论 |
|---|---|---|
| 源码与范围 | git diff/check；generated内容无差异；main_widget原始hash | PASS |
| 编译链接 | wrapper仅build-debug Editor/Player；managed离线Debug三项目0warning/error | PASS |
| CPU基线 | `m0-cpu-02/baseline-result.json` | 48 checks PASS |
| 报告与副本回归 | `m4-report-regression/test-result.json`、`m4-report-cli-regression/cli-result.json` | 38+7 PASS |
| GUI已得证据 | `m2-native-03/gui-build-report.json`、dirty/state/cancel、`parity-result.json` | 实际Build0、内存1实体/磁盘0、保存快照hash一致、CLI包语义与载荷一致 |
| GUI BuildRun | `m2-native-03/player-runtime.log`、`editor-runtime.log`、lifecycle JSON | 私有exe/cwd/userData实际启动，scene loaded/shutdown；本轮Player退出码unavailable，Editor0 |
| 真实发布拒绝 | `m3-static-04/validation-result.json` | 13 CLI PASS；坏hash原CLI4，缺文件/依赖/源码/遍历/坏PE/已有日志拒绝，纠正重跑 |
| 官方非交互运行 | `m3-runtime-01/runtime-result.json`、frames.csv | 移动副本+最小PATH，11.08s、3帧、自然exit0、源包hash不变 |
| 安装归档crash | `m4-distribution-04/distribution-result.json` | 35项PASS；mutex/失败清理/保留用户数据/zip/导出/脱敏 |
| 工具交付 | `delivery/delivery-manifest.json`、tool-help.log | 两ZIP真实可用CLI help0 |
| 人工/最终修后视觉 | 用户明确跳过 | USER_SKIPPED |

M4验证包括外持目标Local Mutex时两个真实子进程被拒绝；stage复制后文件/目录前缀冲突仅清理fresh stage、原安装不变；
用户修改配置与incoming冲突时拒绝；成功升级保留user-notes及previous树；部分卸载锁文件失败留下owner，修正重试后保留用户配置/新增文件。
成功升级旧树留存；目录切换第二步恢复分支未另行注入故障。报告不声称所有I/O故障组合均经过实测。

## Decision Log / Surprises & Discoveries

- 原report缺耗时/阶段byte字段，以null/unavailable表示；逻辑归属byte与物理包byte区分。
- build report/Manifest双ID不一致拒绝；verify自身运行ID不被误当包buildID。
- 仅build-debug；GUI通过原--no-build-player/--player复用真实预编译Player，未触发其他preset。
- 私有副本显式opt-in、默认沿用原行为，复制在后台；仅副本写现有userDataRoot，原发布包字节不受运行影响。
- 原生输入工具type_text与自绘键盘路径存在差异；原生物理键与文件选择器实测可用，不把工具输入差异归为产品功能PASS。
- 初始缺DLL、fixture异常catch、依赖分类和M4收据序列化失败均保留原FAIL目录，后续成功使用新目录，未覆盖/放宽oracle。

## Known Follow-ups / Non-goals / Limits

- 最终Light弹窗本地主题语义色修复已编译，修后视觉及剩余运行中GUI cancel/close、故障重跑、WinForms新交互均USER_SKIPPED。
- .NET8与Windows/DX12/GPU驱动为外部条件；实际Debug PE导入Debug CRT/OpenMP，不认证无开发运行库的新系统。
- Player日志仍含terrain纹理缺项、shader-not-ready和Type.cpp反射静态分配leak；保留日志，不归因/关闭或修改核心。
- LT-001保持Open；用户放行仅原LightTransport M5。原BuildPipeline M4/M5与其他Sprint/集成Gate由其owner维护。
- Crash文本脱敏为best effort，必须检查后才手工分享；原dump含任意内存，默认省略，显式opt-in也明确未经脱敏。无实际用户dump收集/上传。

## Outcomes / Resume Protocol

实现与非交互验证交付完成。先读progress/本报告/maintainer-guide，使用fresh证据目录重跑；原生人工证据若需补齐，明确作为新验收，不改写USER_SKIPPED历史。
回滚按M4→M3→M2→M1→M0逆序独立提交；不删除用户运行数据/既有证据，核心无需随工具移除改变。
