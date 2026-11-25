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

M2 — 反射、依赖图与 Variant 浏览 · PASS；下一阶段 M3

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | `0bc76761` + review fix `97e608c1` | `s2\m0-acceptance-3\result.json` / `m0-review-fix-2` |
| M1 | PASS | `4122aa42` + cancel sync `29e28f2d` | `s2\m1-acceptance-6` / `m1-cancel-review-1` |
| M2 | PASS | 本阶段独立提交（git log） | `s2\m2-acceptance-3` / JSON+HTML+raw dump |
| M3 | NOT_STARTED | — | — |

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

共享接入状态：NOT_RUN。实际 Editor/Player、GPU、人工操作分别记录。

## Blockers

M0–M2 无阻塞。完整 Engine/Editor Debug 由协调者串行调度；不得用旧 Suite 环境证据代替。

## Known Follow-ups

源导航不实现预处理器；外部 include roots 需显式配置。VS Code 手工交互未运行，M0 交付 Gate 为 fixture + installable VSIX。
M1 仅显式源码编译；未声称 runtime variant、Engine ShaderArtifact/PSO 等价；native DXC @response 不支持。

## Next Step

M2 提交后读取 M3，完成诊断工作流与交付。

## Outcomes

M0–M2 已交付 metadata/include 导航、显式 DXC 编译/重放、真实反射/依赖/Variant JSON+HTML 和可安装 VSIX；M3 未执行。

## Resume Protocol

先读本文件、README、../PARALLEL_PROTOCOL.md 和当前 milestone；按最新证据恢复，不重新扫描全部文档。必需 Gate 未 PASS 不得推进。
