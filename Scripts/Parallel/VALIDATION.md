# AI Peripheral Sprint 环境实际验证报告

日期：2026-11-24（Asia/Hong_Kong）。环境准备验收 **PASS**；S1–S7 仍未开始。

## 基线与证据

- 共同 commit：`8cc61d39542de835ec6566fcfa91da7268eea0fd`。
- 主工作树原有 dirty changes 保留；未提交 Sprint 计划以文档快照提供，附来源和 SHA256。
- Suite：`F:\AiluEngine\Parallel\ai-peripheral-env-20261124`。
- 保留的源码：`worktrees\verify-a` / `worktrees\verify-b`；两个独立 `codex/ai-peripheral/...` 分支。
- 总证据根：`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-env-20261124`。
- 汇总：证据根 `validation-summary.json`；包含最终保护文件检查、状态、测试报告和工具哈希。
- 首次完整配置/编译/运行证据：`environment-validation\run-20261124T1339188790`。
- 禁用跨任务构建服务复用后的增量回归：`environment-validation\run-20261124T1355171035`。
- 保护与实际清理证据：`guard-validation\run-20261124T1348128815\report.json`。
- MCP 准备：`mcp-preparation.json`。原始失败记录保留，没有覆盖为成功。

## CMakePresets.json 检查

原 presets 使用 `F:/AiluEngine/build/${presetName}`、`F:/AiluEngine/artifacts`，player-debug 还与 debug 复用目录。
直接从多个 Worktree 调用会污染共享产物。

每个私有 Worktree 生成隐藏上游 bridge 与独立 `CMakeUserPresets.json`，保留 `debug/build-debug` 名称。
主仓库 presets 哈希不变。两个真实 configure 均成功；篡改 cache 指向旧 artifacts 后启动检查正确拒绝。

## CMakeLists.txt 检查

核查根、Engine、Editor、Player、Test、Tools、Plugins 和 AHT 的 CMake，以及 `Engine/post_build_script.bat`。
主要输出由 `AiluBuildPath` / `AILU_PLAYER_ARTIFACT_ROOT` 控制；AHT 和两个插件仍输出到各自源码树，因此必须物理隔离 checkout。

两个实际 CMake File API codemodel 各检查 **1,140 个配置/target artifact 条目**，所有主产物路径均位于本任务 Worktree、build 或 artifacts。
两个任务的 CMakeCache、实际 exe、反射 stamp/cache 分离；没有使用 build-develop。
本机 CMake 4.3.2，generator 为 Visual Studio 18 2026 x64。

## 第三方 SDK 检查

现有 Packages 包含 DXC、FBX SDK、Jolt 5.6.0、FidelityFX SDK 2.3.0、OIDN 2.5.1、Streamline SDK 2.14.1。
必要的 DXC、FBX、Jolt 和本机已解包 FreeType 2.13.3 复制到全新只读共享快照；Jolt commit/diff 有检查。
FreeType 使用固定本地 source provider，关闭 FetchContent 下载；可选 GPU SDK 明确 OFF。

**2,437 个快照文件的 SHA256 前后一致**；根目录新建文件、已有嵌套 FreeType 文件和 DXC import lib 的写访问均被实际拒绝。
原 SDK ACL 未修改。初次误判的 reparse 属性已确认是 OneDrive Cloud tag `0x9000601a`；工具允许读取 cloud 输入，拒绝真正路径别名。

## Submodule 检查

两个 Worktree 各自初始化 `.gitmodules` 的 **8 个 Submodule**：DirectXTex、ImGuizmo、box2d、imgui、implot、lua、sol2、tracy。
使用协调者本地对象库 reference，checkout/index 独立，实际 HEAD 与共同基线 gitlink SHA 逐项匹配。
未改变主工作树的第三方源码，不共享可写 Submodule checkout；后续 Check 也核验 revision。

## AiluHeadTool 检查

两个任务均通过 `cmake --build --preset build-debug --target AiluHeadTool ailu_reflection_codegen RhiDeviceCapsSmoke` 的真实编译。
代码生成实际运行，AHT exe、`AHT/cache.txt`、namespace map、反射 stamp 和 generated 源码目录各自独立。
保留 AHT 既有相对层数布局，未修改 generator 或手工编辑 generated 文件。

## Editor 配置检查

每个任务复制独立 EngineConfig、EditorConfig、dock_layout、imgui.ini，清空旧 `_scene_path`，启动时使用私有 cwd 和显式 `--dock-layout`。
修改 A 的配置后，B 的文件哈希不变。跨任务 Junction 被检查实际拒绝。

此项通过源码、配置与物理写入检查；**未构建/启动完整 Editor，未作原生输入或视觉验收**。

## MCP Session 检查

源码确认 Editor 在 `<project>/.ailu/editor_session.json` 保存 PID/project/随机 pipe Session；MCP 支持显式 `--project`。
两个现有 MCP Server 均实际离线编译成功，分别使用自己的 obj/bin/NuGet/home；不修改全局 MCP 配置。
恢复使用本机已有引用包作只读消费的 fallback，新状态写入任务目录；禁用共享编译服务、节点复用、遥测和首次运行证书生成。

负向测试实际拒绝：其他任务 project、错误 executable 的 PID、无 Editor Session 启动。
**未做真实 Editor pipe 连接/MCP 工具调用验收**。本机 SDK 为 11.0.100-rc.3.26522.148，目标为现有 net8.0 项目；NETSDK1057 属提示。

## DDC 检查

源码确认 `DerivedDataCache` 使用 Library 根下的 `Artifacts`。两个私有项目各自包含 `Library/Artifacts`。
并行子进程在相同相对路径写入不同哨兵后，双方内容仍各自正确。
这是目录隔离证明；没有导入真实资源或验证 DDC hit/miss。

## Cook Cache 检查

源码确认 CookPipeline 在 `Intermediate/BuildCache` 写 cache/report；项目 Intermediate 和 Build 均私有。
两个并行子进程的同名 cache 路径哨兵不互相覆盖。**未执行实际 Cook/package**。

## 测试工程路径检查

两个任务分别新建空白 `Peripheral.ailuproject`，GUID 不同，Assets/Config/Library/Intermediate/Saved/Build 均为相对私有目录。
未使用真实 AiluTestProj；TEMP、runtime cwd、日志和证据目录分别隔离。

两个真实 `RhiDeviceCapsSmoke.exe` 并行执行，分别 **46 checks / 0 failures**；该程序是纯 CPU 契约测试，不创建 GPU device。
源码同相对路径写入测试、不同二进制位置、cwd/TEMP/缓存/Session 目录写入均通过，隔离套件共 **41 项 PASS**。

## GPU / Editor 原生交互互斥检查

所有 Suite 共用固定 GPU/Desktop OS 文件独占锁，另有每任务执行锁。
独立进程持有 Gpu 时，Desktop 竞争者返回 WAITING_FOR_RESOURCE；正常释放、硬进程退出后均可重新获取。
锁记录 run/task/PID/child PID/机器；已实现残留子进程检查，不自动终止其他任务。

锁竞争机制已实际通过；**未执行 GPU workload 或 Editor 原生输入**。未通过 wrapper 的其他应用仍需维护者协调。

## 状态及安全清理检查

Status 返回基线、分支、路径、guard、进程、dirty 状态和启动指令位置。
实际拒绝重复任务覆盖、路径穿越、未跟踪源码、伪造共享 build 路径以及错误 Session。

先用两个主要 Worktree 完成隔离验证，再用额外一次性 Worktree 验证清理。
cleanup-probe / cleanup-probe-2 均有完整文件哈希归档，保留 branch/build/binaries/evidence；两个主要 Worktree 继续保留。
Git for Windows 部分注销后删除失败的情况已遇到并修复：持久化恢复点、验证归档与残留文件，再仅清理任务目录。
保护套件 **9 项 PASS**，包括实际成功的归档清理。

## 原有数据保护

两轮验证各自对主工作树 **1,724 个 tracked 源码/配置文件**及以下 **4 个既有产物/缓存**逐项检查 SHA256，各轮前后一致：

- `F:\AiluEngine\build\debug\CMakeCache.txt`
- `F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe`
- `F:\AiluEngine\artifacts\out\engine\lib\x64\Debug\Engine_d.dll`
- 主工作树 `AiluHeadTool\bin\x64\debug\AiluHeadTool.exe`

未对旧构建目录执行 configure/build/clean；没有删除/覆盖原有构建产物，没有改核心引擎代码，没有开始 S1–S7。
本次交付仅新增 `Scripts/Parallel` 和环境 ExecPlan；未提交、合并或 push。

两轮之间，主工作树已有 dirty 文件 `Editor/Src/Widgets/RenderGraphTextureWindow.cpp` 和 `Test/TaaGpuAcceptance.cpp` 更新过。
本工具不写这两个协调者路径，具体外部写入进程未确认，文件保留原样。最终保护基线采用较新一轮成功快照，当前文件与该快照一致；
不声称整个交付期间主工作树完全静止。差异哈希记录在证据根 `between-run-main-tree-changes.json`。

## 已处理问题及验收边界

- 修复 PowerShell helper 与 git 命令同名递归、多条 pwsh 解析、Git 相对 common-dir 比较。
- 修复 OneDrive Cloud tag 与 Junction 混淆、Windows 部分清理恢复、.NET 离线恢复及构建服务复用。
- FreeType 的 CMake compatibility deprecation、AHT 的 RenderPass multi-namespace 警告保留；不是本次环境功能失败。
- 未做完整 Engine/Editor/Player 编译、GPU/视觉/原生输入、真实 MCP 握手、实际资产导入/Cook。环境 PASS 不替代这些功能 Gate。
