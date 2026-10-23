# String/Path/Unicode ExecPlan — Progress / Resume State

> **唯一进度文件**。初始化时所有工作 `TODO`；计划编写期间没有执行任何仓库修改、构建或测试。

## Current Milestone

- Milestone: `M0 — Audit & Baseline`
- Status: `TODO`
- Current Task: `T0.1`
- Branch: `待实施时填写`
- Base SHA: `待实施时填写`
- Last Verified SHA: `无`
- Working tree dirty files (unowned): `待实施时填写`
- Environment (Windows/MSVC/CMake/SDK/GPU): `待实施时填写`
- Last Update: `2026-10-23（仅计划建立）`

## Progress

| Milestone | Status | Tasks | Evidence | Gate |
|---|---|---|---|---|
| M0 Audit & Baseline | TODO | T0.1–T0.5 | — | AUD-01..06 |
| M1 Encoding Core | TODO | T1.1–T1.5 | — | ENC-01..10 |
| M2 Path & IO | TODO | T2.1–T2.6 | — | PATH-01..12 |
| M3 Asset & Resource | TODO | T3.1–T3.7 | — | AST-01..14 |
| M4 Import & Shader | TODO | T4.1–T4.6 | — | IMP-01..10 |
| M5 Log & Editor UI | TODO | T5.1–T5.7 | — | UI-01..13 |
| M6 Full Regression | TODO | T6.1–T6.5 | — | FIN-01..10 |

### Task checkpoint

| Date | Task | Files changed | Exact command / exit | Test IDs result | Evidence path | Commit SHA | Next |
|---|---|---|---|---|---|---|---|
| — | — | — | NOT RUN | NOT RUN | — | — | T0.1 |

## Decision Log

| ID | Date | Decision | Reason / Alternative |
|---|---|---|---|
| D001 | 2026-10-23 | 引擎文本以 UTF-8 `String` 为主，路径专用 `Path` | 避免字符串任意转换及 C++20 `char8_t` 大范围传播 |
| D002 | 2026-10-23 | `AssetPath` 与 `SystemPath` 语义分离，迁移须保留旧数据 | 资产键、GUID、序列化是高风险路径 |
| D003 | 2026-10-23 | DXC / Win32 原生 `WString` 合法保留 | API 对外格式本身要求 UTF-16 |
| D004 | 2026-10-23 | 先做只读审计、旧项目 fixture，再修改类型 | 避免只编译成功但资产失踪 |

后续决策 append-only，写明源代码位置、真实证据、备选方案与风险；不要改写过去决策。

## Surprises & Discoveries

- 初始静态观察：`ResourceMgr.h` 中 `AssetPath` / `SystemPath` 均为 `WString`；`Asset::_asset_path` 也为 `WString`。
- 初始静态观察：`Path.cpp` 的多次分隔符合并可能破坏 UNC；需先重现。
- 初始静态观察：UI 输入 `ToChar(...)[0]` 可能截断多字节 UTF-8；需先重现。
- 初始静态观察：`ToWChar` / `ToChar` 对非法输入返回空串，没有可区分的错误状态。
- 实施期间的新发现：`待填写`。

## Validation

| Date | Milestone/Case | Fixture | Exact command | Exit / Result | Evidence | Notes |
|---|---|---|---|---|---|---|
| — | M0 / baseline | — | NOT RUN | NOT RUN | — | 计划未执行 |

### Regression snapshots

| Item | Before | After | Evidence / Interpretation |
|---|---|---|---|
| UTF-8 ↔ UTF-16 round-trip | NOT RUN | NOT RUN | — |
| Resource GUID / URI matches | NOT RUN | NOT RUN | — |
| Asset/Scene serialized golden files | NOT RUN | NOT RUN | — |
| Shader dependency keys | NOT RUN | NOT RUN | — |
| DDC/artifact stable cache key | NOT RUN | NOT RUN | — |
| Unicode OS filename + UNC | NOT RUN | NOT RUN | — |
| Editor Chinese/emoji input and clipboard | NOT RUN | NOT RUN | — |
| Win32/DXC boundary | NOT RUN | NOT RUN | — |

## Blockers

- 当前计划生成环境不具备用户本地 Windows/MSVC/Editor 运行环境，所有真实编译、DXC 和 UI 实测尚未进行。
- 当前仓库的 CMake preset 中固定构建盘符；M0 需验证本地环境是否已有相应配置，不能擅改 `AGENTS.md` 的默认 build 命令。

## Next Step

1. 定位本地仓库并记录 `git status --short`、`git rev-parse HEAD`。
2. 打开 `m0-audit-baseline.md`，仅执行 `T0.1`，分类收集核心字符串/路径使用情况和最小调用链。
3. 如果可行，建立非破坏性 fixture 和 Debug 构建基线；未通过测试留在 M0。

## Known Follow-ups

- 完整中文输入法 composition、复杂 grapheme editing 暂不包含在基础编码统一的门禁内，后续可独立立项。
- 真正长期稳定的编码/路径规则最终同步 `Doc/architecture/`。

## Outcomes

- `Plan created; implementation NOT STARTED`。
- 后续每阶段填入：已改 API、兼容性结论、执行命令、证据文件、SHA、回归与保留的问题。

## Resume Protocol

每次继续：`AGENTS.md → README.md → progress.md → 当前 mX-*.md → 相关源码`。用 `Current Task` 接续；只运行该任务和本阶段需要的验证；每次验证立即更新本文件。必须完成当前阶段的全部 Acceptance 后才能推进。
