# S2 · Progress

## Purpose / Scope

Shader 开发与诊断工具链 的唯一恢复与状态记录；详细范围见 README 和当前 milestone。

## Non-goals / Architecture Constraints

不得代替其他任务进度；遵循 README 和全局并行协议。

## Baseline

- Reference SHA: `61d80838f855df2d6ed6da53bbc3cde12963ea79`
- Actual checkout SHA: `7d079cd1cc8000bdf677fcb07db1a1477c5ef8a8`; branch: `codex/ai-peripheral/ai-peripheral-dev-20261125/s2`.
- Worktree: `F:\AiluEngine\Parallel\ai-peripheral-dev-20261125\worktrees\s2`; build/artifacts: Suite `build\s2` / `artifacts\s2`.
- Evidence root: `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-dev-20261125\s2`; project/runtime are manifest-owned siblings.
- Only managed preset bridge/user presets were dirty at start. Check PASS. Existing package-lock dependencies installed offline in the private task tree/cache.
- Initial npm regression failed on five valid four-factor Blend fields in existing UI shaders; engine `Shader.cpp:1063` already supports four factors.

## Target Outcome / Relevant Files

见 [README.md](README.md)。

## Current Milestone

M3 — 诊断工作流与预览工具 · PASS。S2 独立功能 Gate 全部完成；共享集成 Gate 未执行。

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | `0bc76761` + review fix `97e608c1` | `s2\m0-acceptance-3\result.json` / `m0-review-fix-2` |
| M1 | PASS | `4122aa42` + cancel sync `29e28f2d` | `s2\m1-acceptance-6` / `m1-cancel-review-1` |
| M2 | PASS | `fce66726` | `s2\m2-acceptance-3` / JSON+HTML+raw dump |
| M3 | PASS | 本阶段独立交付 commit（git log） | `s2\m3-delivery-acceptance` + `s2\m3-vscode-delivery` |

## Decision Log

| ID | Date | Decision | Reason / Approval |
|---|---|---|---|
| D000 | — | 初始计划 | 无实现决策 |
| D001 | 2026-11-25 | 沿用当前 metadata producer；工具兼容二/四因子 Blend | 核实 Engine/Src/Render/Shader.cpp，未修改引擎或 HLSL |
| D002 | 2026-11-25 | 异步、当前文档 include closure 索引；256 文件/64 层；分支/guard 不求值 | 不同步扫描仓库；缺失、宏 include、循环均 Information，不伪装编译错误 |
| D003 | 2026-11-25 | M0 C++ build N/A | 仅 TS、schema 描述和独立 PS 验收脚本，无 C++/CMake 输入改动；协调者另调度新基线完整 Debug |
| D004 | 2026-11-25 | DXC argv 编译 + 工具自有 schema=1 JSON response/replay；不称 native @ 支持 | DXC 1.7 本机 help 无 native @；UTF-8/UTF-16 原生 probe exit1，而 direct argv exit0 |
| D005 | 2026-11-25 | 诊断定位读取 -Fe UTF-8 文件；stdio 保留原始文本 | 本机 ACP936 导致 console Unicode 路径损坏，-Fe 实测路径/行/列准确；无需新依赖 |
| D006 | 2026-11-25 | M1 C++ build N/A | TS/JSON/PS only，无 C++、CMake 或运行时行为改变 |
| D007 | 2026-11-25 | 从真实 DXC dump 提取 register/space/cbuffer 原始字段，保留 line/hash | 缺成员大小为 null；unbounded 为显式 kind；不推算 nested layout/cache |
| D008 | 2026-11-25 | Lexical include graph 保留条件/cycle，DAG 视图仅去 back-edge | 公用异步 scanner，不伪装 compiler closure；Variant 总预算 <=10000，理论 BigInt 与实际编译证据分开 |
| D009 | 2026-11-25 | M2 C++ build N/A | 独立 TS CLI/report，无 C++/CMake 输入或运行时格式变化 |
| D010 | 2026-11-25 | 第一版 Playground 为离线编译/可验证产物；GPU preview 未实现 | M3 明确范围；不重建渲染器，不将后续 preview 冒称已完成 |
| D011 | 2026-11-25 | 真实 VSIX 安装与独立测试 harness ID 分离 | 目标从私有 extensions 安装目录激活，包内 JS hash 与构建一致；并非 developmentPath 加载替代安装 |
| D012 | 2026-11-25 | close/open fixture 使用文档保证的 language-change 事件，并观察真实 DXC spawn | 本机 @types/vscode 明确 editor tab 关闭不保证文档 dispose；不依赖固定等待或假进程 |
| D013 | 2026-11-25 | M3 C++ build N/A；保留任务目录待协调审阅 | 全部 TS/JSON/PS/文档在 allowlist，无 C++/CMake 写入；completed 目录超出当前任务写域 |

## Surprises & Discoveries

- 原 extension 只索引当前文档；现增加递归 include entry completion/F12、全部重载位置及 Pass/Keyword document outline。
- 原 npm 回归发现五个工具误报；保留 `m0-acceptance-1/2` 原始失败日志，补合法 2/4、非法 3/空值/无效枚举 fixture 后修正 consumer。
- VSIX 打包成功，既有缺 repository/LICENSE 警告保留；未声称 VS Code 人工交互验收。
- M0 review correction：记录打开根文档的 include closure；include 编辑/保存仅重建相关父文档，`.hlsli` 和 includeDirectories 配置变化也触发重建。
  include 的磁盘读取不调用 openTextDocument，避免创建根文档事件链；补父符号重命名、关闭根文档后丢弃异步结果的 fixture。
- M1 保留原生 @response、Unicode console 和一处 fixture TS 类型错误的原始失败；最终验收未降低 oracle。
- 真实取消区分启动前与已启动子进程，fixture 要求后者 started=true；不把未启动取消冒称进程终止。
- M1 review correction：在途取消由 owned DXC `spawn` 事件触发，保留 started=true 断言，移除固定 20ms 等待与慢 fixture。
- M2 首轮真实 fixture 发现 cbuffer 结束行被误计成员，已修正 parser，保留 `m2-acceptance-1` 失败证据。
- 已知实际 dump：Known b2/space3，t4/space1，s5/space1，u6/space2；成员 offset 0/16/20/32，总 size96。
- 当前编译记录增加 root source 前后 hash 与 bytecode hash；旧无 hash 记录/不存在记录为 unavailable，不冒称已编译变体。
- M3 新增四个实际工作流命令、诊断 Webview（禁脚本、主题语义颜色）、可配置保守 lint、独立文档 CLI 和只读目录统计 CLI。
- 缓存统计仅目录 metadata；不读运行时格式、不修复/删除，不跟随链接；输入输出不能重叠，partial/cancelled 标不完整，unavailable 为 null。
- M3 旧图形 `debug.hlsl/PSMainError` 与 Compute `ray_trace/oidn_pack.hlsl/PackHDR` 均完成真实编译→反射→报告→文档，源文件 hash 不变。
- 首次 host F12 fixture 的路径大小写比较错误、追加关闭tab fixture 的生命周期假设错误均保留原失败；未删除 oracle。
  最终以 Windows 路径比较核验精确目标，并用文档保证的真实 close/open 事件覆盖旧结果不回填。
- 所有按文档读取的设置声明 resource scope；最终 host 无本扩展 scope 警告。内置 git/markdown 的自身警告独立保留。
- Controller、collection、panel、timer 的 owner/disposal 明确；close/unload 取消自有进程或任务并拒绝晚到 UI/state 写入。

## Validation

| Date | M | Command / oracle | Result | Evidence |
|---|---|---|---|---|
| 2026-11-25 | M0 | PeripheralWorkspace Check | PASS | manifest/START-HERE + wrapper 输出 |
| 2026-11-25 | M0 | Invoke Cpu → Test/ShaderTools/Run-Acceptance.ps1 -evidence_root `<root>/m0-acceptance-3` -package | PASS | `m0-acceptance-3/result.json`, `npm-test.log`, `vsix.log`, `ailu-shader-tools.vsix` |
| 2026-11-25 | M0 | npm test：TS 编译、旧 parser tests、仓库 81 shader regression、新 include fixtures | PASS，0 error / 2 warnings | 同上 |
| 2026-11-25 | M0 | include fixtures：CRLF/Unicode、条件/循环/宏/缺失、边界/取消、outline、精确 F12、alias、无效字段、Blend | PASS | 同上 |
| 2026-11-25 | M1 | Invoke Cpu → Run-Acceptance.ps1 -evidence_root `<root>/m1-acceptance-6` -dxc_path `<suite>/deps/Packages/dxc/bin/x64/dxc.exe` -package | PASS | `m1-acceptance-6/result.json`, `npm-test.log`, `vsix.log`, VSIX |
| 2026-11-25 | M1 | 真实 VS/PS/CS；语法错/缺 include、Unicode/spaces 文件定位、退出码；启动前/在途取消、timeout、失败无成功产物 | PASS | `compiler-fixture-summary.json` + unique compiler runs |
| 2026-11-25 | M1 | CLI @JSON response replay；schema 缺失/非1/结构错误拒绝；缺 SDK/越界输出拒绝 | PASS | 同上；各 invalid-request JSON 保留 |
| 2026-11-25 | M1 | DXC --version/-help 与 native response 对照 | 1.7.2308.7；native @ UNSUPPORTED，工具 JSON response PASS | `m1-dxc-response-probe/result.json`; `m1-acceptance-6/dxc-help.log` |
| 2026-11-25 | M2 | Invoke Cpu → Run-Acceptance.ps1 -evidence_root `<root>/m2-acceptance-3` -dxc_path `<suite>/deps/Packages/dxc/bin/x64/dxc.exe` -package | PASS | `result.json`, `npm-test.log`, `analysis-fixture-summary.json`, VSIX |
| 2026-11-25 | M2 | 已知反射成员/偏移/大小/register/space 与 raw dump 行逐项核对；未知格式/缺输入 unavailable；unbounded kind | PASS | `analysis-fixture-summary.json` / report + reflection.dump.txt |
| 2026-11-25 | M2 | 条件 include、cycle back-edge、DAG 独立无环 oracle、注释 include 排除 | PASS | 同上 |
| 2026-11-25 | M2 | 2^1000 理论组合，仅枚举7；跨Pass总预算；启动后异步取消；HTML转义、compiled/unavailable区分 | PASS | 同上 |
| 2026-11-25 | M3 | Invoke Cpu → Run-Acceptance.ps1 -evidence_root `<root>/m3-delivery-acceptance` -dxc_path `<suite>/deps/Packages/dxc/bin/x64/dxc.exe` -package | PASS | `result.json`, `npm-test.log`, `vsix.log`, VSIX |
| 2026-11-25 | M3 | 保守 lint severity/off；文档CLI；cache只读hash/限制/null/重叠拒绝/CLI失败退出码；既有图形+Compute E2E | PASS | `workflow-fixture-summary.json` + corresponding compile/report/docs runs |
| 2026-11-25 | M3 | Invoke Desktop → Run-VsCodeSmoke.ps1（私有 user-data/extensions/workspace），VS Code Insiders 1.105.0 | PASS，10项真实host checks | `m3-vscode-delivery/extension-host-result.json`, install/uninstall logs |
| 2026-11-25 | M3 | 实际安装包激活/hash、7commands注册、Pass/F12、规范化/保存、lint配置、SDK编译、Webview/反射、docs/cache、close/open晚到结果、include失效 | PASS | 同上；卸载后 extension list 为空，自有 Code 进程已退出 |
| 2026-11-25 | M3 | 原生键鼠 / 人工视觉 / GPU preview | NOT_RUN / NOT_RUN / NOT_IMPLEMENTED | host报告分别记录；非第一版离线功能Gate |

共享接入状态：NOT_RUN。实际 Editor/Player、GPU、人工操作分别记录。

## Blockers

M0–M3 独立 Gate 无阻塞。未执行跨任务集成；不要求公共 Engine API/CMake glue。完整 Engine/Editor Debug 由协调者单独记录，本 TS 工具不声称该构建结果。

## Known Follow-ups

源导航不实现预处理器；外部 include roots 需显式配置。VS Code 手工交互未运行，M0 交付 Gate 为 fixture + installable VSIX。
M1 仅显式源码编译；未声称 runtime variant、Engine ShaderArtifact/PSO 等价；native DXC @response 不支持。
第一版 GPU preview 未实现；没有新增核心 API 请求。运行时 cache 解码、nested layout 推算及 include revision 编译等价不可用。
支持矩阵/用户手册在 `Tools/AiluShaderTools/README.md`；owner/lifecycle/移除/验证见 `maintainer-guide.md`；共享请求见 `integration-request.md`（无需 glue）。

## Next Step

协调者审阅各 milestone commits、allowlist 和证据；按用户指示保留独立分支，禁止自动 merge/push。若无代码变更无需重复运行已通过检查。

## Outcomes

M0–M3 已完成实际实现与独立验收：metadata/include 导航、显式 DXC 编译/重放、真实反射/依赖/Variant JSON+HTML、工作流/文档/只读统计。
最终可安装 VSIX：`m3-delivery-acceptance/ailu-shader-tools.vsix`；实际安装/激活/commands/卸载已验证。未合并、未push、未改共享/核心文件。

## Resume Protocol

先读本文件、README、../PARALLEL_PROTOCOL.md 和当前 milestone；按最新证据恢复，不重新扫描全部文档。必需 Gate 未 PASS 不得推进。

## 2026-11-26 · Installed plugin path-error hotfix (0.1.1)

### Purpose / Scope / Baseline

用户本轮明确只修插件报错，不开发 GPU preview。保留以上第一批历史验收记录。
新 task `s2-output-fix` 由 PeripheralWorkspace New 建立，Check PASS；未更改 Suite baseline。
Suite `F:/AiluEngine/Parallel/ai-peripheral-integration-20261125-02`；baseline `1a5c0e6ede1e5968676b73b2689cf40210d01cdd`。
实现仅在 `worktrees/s2-output-fix`，主干修复前 HEAD `0445658bcc55e4867fdccf8c4254451accf26832`。
证据根：`F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-integration-20261125-02/s2-output-fix/reports/output-fix`。

### Progress / Decision Log / Surprises & Discoveries

- PASS：已安装 0.1.0 的空输出路径复现原报错，见 `installed-reproduction.log`。
- 根因：默认空 output/DXC 设置直接传入显式路径 API；产品又错误硬编码测试证据盘符，旧 host fixture 总预先配置路径而漏测默认行为。
- 修复：四个 VS Code 工作流空 output 设置使用 globalStorageUri/outputs；显式绝对路径仍可覆盖，唯一 run 子目录与已有文件保护保留。
- 修复：DXC 空配置依次搜索当前文档 workspace 的现有 SDK 和绝对 PATH 目录；显式无效配置明确提示 ailuShader.dxcPath，不下载工具。
- CLI 仍要求显式绝对路径；将旧“只能写 F 盘”负例改成相对路径拒绝，原因是测试证据位置与产品输出策略必须分开；新增默认/覆盖/独立目录/文件保留测试。
- cache 输入输出重叠、真实 DXC 成功/错误/取消/timeout、反射与生命周期 oracle 均保留。
- `vscode-default-01` 在真实编译 SUCCESS 后因新测试路径大小写比较失败；改为 Windows 规范化比较，保留失败证据。
- 版本 0.1.1；无新增依赖、Engine/CMake/HLSL 改动。managed preset bridge 不提交。

### Validation / Outcomes

- PASS：Check；Invoke Cpu → Run-Acceptance.ps1 + package，`acceptance-02/result.json`、`npm-test.log`、VSIX。
- PASS：TS 编译、81 shader 回归（0 error / 2 warnings）、默认路径/DXC发现、真实 VS/PS/CS、反射/include/variant、docs/cache 与既有 shader E2E。
- PASS：统一 Desktop 锁下 Invoke → Run-VsCodeSmoke.ps1 -default_output，实际安装 0.1.1、独立 profile/extensions/workspace，12 项真实 host 检查。
- `vscode-default-02/extension-host-result.json`：VS Code 1.148.0；所有 27 个产物 JS hash、7 commands、空路径诊断/实际 SDK 编译/反射/docs/cache、显式覆盖、关闭取消/include 失效均 PASS；私有安装卸载成功。
- build-debug N/A：仅 TS/JSON/PS/文档，无 C++ 编译输入变化（沿用 D003/D006/D009/D013）；不将旧 Engine 构建称为本次重新构建。
- 原生键鼠、人工视觉 NOT_RUN；GPU preview NOT_IMPLEMENTED，不属于本次授权范围。

### Blockers / Next Step / Resume Protocol

功能 Gate 无阻塞。提交后由协调者将本修复应用到主干并安装同一已验证 VSIX；日常现有窗口需要 Reload Window 才加载新版本。
恢复时先读本节与实际安装结果；不要重新启动 GPU preview 或其余 Sprint 任务。

### Delivery result

- 修复已应用到主干 `02d09da3`（task commit `708de5ab`）；未 push。
- 日常 VS Code 已安装同一验收 VSIX 0.1.1，27 个 JS module SHA256 与验收构建逐一一致，7 commands manifest 齐全。
- 安装证据与原 0.1.0 备份：`F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/s2-vscode-path-fix-install-20261126-01/result.json`、`install.log`、`backup-0.1.0`。
- 当前日常窗口未强制重启；用户执行 Developer: Reload Window 后加载新版。本次没有新 GPU 功能或跨任务集成请求。

## 2026-11-26 · Metadata coloring compatibility hotfix (0.1.3)

### Purpose / Scope / Baseline

修复用户在实际 cpp profile 重载后 metadata 块只显示普通注释颜色的问题。本轮无 GPU preview 或引擎代码改动。
沿用 s2-output-fix task；实现起点 `60145026`，主干修复前 `bb9a085b`。原 profile 0.1.0 → 0.1.1 漏装问题已通过显式 `--profile cpp` 更正。
本次证据根：`F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/s2-highlighting-fix-20261126-01`。

### Progress / Decision Log / Surprises & Discoveries

- 实际运行 trace `color-probe.jsonl` 证明 blit 24 个 fields、48 个 key/value ranges 正确，visible editor URI 也匹配；实际画面仍未显示装饰颜色。
- 字体样式与 GPU on/off 对照均未恢复颜色；0.1.2 仅中间探测版，不作为最终修复。不能将实验性 GPU 判定为已证实根因。
- 最终添加注入既有 `source.hlsl` 的 TextMate grammar，让 metadata key/value 走原生 syntax token；保留 HLSL language server/provider。
- 范围为 info/pass/properties 块；沿用现有 semantic scope 对应的主题角色，包含 legacy bein、15 类字段、未知字段及属性类型/annotation。
- 普通注释、block comment 内伪 marker、metadata 之后的 HLSL token scopes 保持原样。grammar 只决定着色，不改变 parser/diagnostic/metadata 语义。
- 补 visible editors 变化时刷新既有 decorations，覆盖恢复/分栏时机；不引入新全局状态。
- 临时安装探测代码已移除；最终安装 27 个 JS 与 grammar 均逐项 hash 验证。cpp settings 已逐字节恢复原件，原 GPU on、Eva Dark 与 Victor Mono 保留。
- 原生调试工具阻止控制台粘贴后未绕过；最终通过 bundled TextMate/Oniguruma 的独立 runner 与实际窗口画面验收。

### Validation / Outcomes

- PASS：Invoke Cpu → Run-HighlightGrammar.ps1，VS Code 现有 bundled tokenizer + 已安装 shader-validator 的实际 HLSL grammar；无下载或依赖新增。
- `grammar-02/grammar-result.json`：15 类字段 key/value、未知字段、property、CRLF/LF、Unicode/legacy alias、普通/block comment 隔离、blit 48 tokens 与后续 HLSL token 精确不变。
- PASS：Invoke Cpu → Run-Acceptance.ps1，`acceptance-01/result.json` / npm-test.log / VSIX；TS 编译、81 shader 回归、真实 DXC/反射/输出路径/docs/cache 通过。
- PASS：Invoke Desktop → Run-VsCodeSmoke.ps1 -default_output，`host-02/extension-host-result.json`，13 项实际安装包 host 检查，含 grammar 注册/asset hash，卸载仅私有副本。
- PASS：统一 Desktop lock 内安装至 Default + cpp 0.1.3，27 个 JS/grammar hash 与已验收产物一致，`final-install-result.json`。
- PASS：实际日常 cpp 窗口原生 Reload Window 后，Eva Dark + 原 GPU on 下 blit 三个 Pass 字段名与值恢复不同颜色，HLSL 正常显示；CUA 工具返回图像为实际会话视觉证据。
- build-debug N/A：仅 TS/JSON/PS/文档，无 C++ 构建输入变化；没有以旧 Engine 构建代替此次测试。

### Blockers / Next Step / Resume Protocol

着色修复已完成实际视觉验收，用户无需再次重载；未 push。后续仅需提交并将此修复应用到主干，不开展 GPU preview。
需要恢复时先核对 cpp profile registry、已安装 0.1.3 与以上证据；不要只核对默认 profile。
