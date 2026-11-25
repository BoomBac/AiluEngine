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

M0 — 现有扩展补强 · PASS；下一阶段 M1

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | 本阶段独立提交（git log） | `s2\m0-acceptance-3\result.json` / VSIX |
| M1 | NOT_STARTED | — | — |
| M2 | NOT_STARTED | — | — |
| M3 | NOT_STARTED | — | — |

## Decision Log

| ID | Date | Decision | Reason / Approval |
|---|---|---|---|
| D000 | — | 初始计划 | 无实现决策 |
| D001 | 2026-11-25 | 沿用当前 metadata producer；工具兼容二/四因子 Blend | 核实 Engine/Src/Render/Shader.cpp，未修改引擎或 HLSL |
| D002 | 2026-11-25 | 异步、当前文档 include closure 索引；256 文件/64 层；分支/guard 不求值 | 不同步扫描仓库；缺失、宏 include、循环均 Information，不伪装编译错误 |
| D003 | 2026-11-25 | M0 C++ build N/A | 仅 TS、schema 描述和独立 PS 验收脚本，无 C++/CMake 输入改动；协调者另调度新基线完整 Debug |

## Surprises & Discoveries

- 原 extension 只索引当前文档；现增加递归 include entry completion/F12、全部重载位置及 Pass/Keyword document outline。
- 原 npm 回归发现五个工具误报；保留 `m0-acceptance-1/2` 原始失败日志，补合法 2/4、非法 3/空值/无效枚举 fixture 后修正 consumer。
- VSIX 打包成功，既有缺 repository/LICENSE 警告保留；未声称 VS Code 人工交互验收。
- M0 review correction：记录打开根文档的 include closure；include 编辑/保存仅重建相关父文档，`.hlsli` 和 includeDirectories 配置变化也触发重建。
  include 的磁盘读取不调用 openTextDocument，避免创建根文档事件链；补父符号重命名、关闭根文档后丢弃异步结果的 fixture。

## Validation

| Date | M | Command / oracle | Result | Evidence |
|---|---|---|---|---|
| 2026-11-25 | M0 | PeripheralWorkspace Check | PASS | manifest/START-HERE + wrapper 输出 |
| 2026-11-25 | M0 | Invoke Cpu → Test/ShaderTools/Run-Acceptance.ps1 -evidence_root `<root>/m0-acceptance-3` -package | PASS | `m0-acceptance-3/result.json`, `npm-test.log`, `vsix.log`, `ailu-shader-tools.vsix` |
| 2026-11-25 | M0 | npm test：TS 编译、旧 parser tests、仓库 81 shader regression、新 include fixtures | PASS，0 error / 2 warnings | 同上 |
| 2026-11-25 | M0 | include fixtures：CRLF/Unicode、条件/循环/宏/缺失、边界/取消、outline、精确 F12、alias、无效字段、Blend | PASS | 同上 |

共享接入状态：NOT_RUN。实际 Editor/Player、GPU、人工操作分别记录。

## Blockers

M0 无阻塞。完整 Engine/Editor Debug 由协调者串行调度；不得用旧 Suite 环境证据代替。

## Known Follow-ups

源导航不实现预处理器；外部 include roots 需显式配置。VS Code 手工交互未运行，M0 交付 Gate 为 fixture + installable VSIX。

## Next Step

M0 提交后读取 M1，仅在其 Entry Gate 满足后实现独立 DXC 编译与错误导航。

## Outcomes

M0 已交付兼容 metadata 消费、异步跨 include 索引、循环提示、Pass/Keyword outline、精确跳转和可安装 VSIX；其余阶段未执行。

## Resume Protocol

先读本文件、README、../PARALLEL_PROTOCOL.md 和当前 milestone；按最新证据恢复，不重新扫描全部文档。必需 Gate 未 PASS 不得推进。
