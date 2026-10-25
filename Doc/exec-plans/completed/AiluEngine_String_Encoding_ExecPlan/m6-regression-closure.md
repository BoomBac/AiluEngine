# M6 — Full Regression, Residual Audit & Documentation Closure

## Purpose / Scope / Non-goals

完成跨系统测试、找出残留不必要的 WString↔String 转换，记录兼容性/性能并更新长期架构约定。**不**引入新的大范围 API 改造，不重写已经通过验收的前五阶段逻辑。

## Architecture Constraints / Baseline

本阶段以前必须明确 M0–M5 `PASSED`；不能把“前几阶段已写完代码”当作验收。旧工程/asset golden 是判断行为的依据。仓库 `AGENTS.md` 默认 Debug 构建验证，不使用 `build-develop`。

## Target Outcome

一个可复现的全链路 Unicode/Path/Asset/Shader/Editor 验收报告，完整剩余 `WString` 使用理由，后续代码可遵循的简短 Architecture 文档，所有关键回归无未知失败。完成后可移动 ExecPlan 到 `Doc/exec-plans/completed/`。

## Relevant Files

`AGENTS.md`; `Doc/architecture/{index.md,asset-system.md,reflection-codegen.md,editor-runtime-boundary.md}`；本 ExecPlan 的 `README.md` / `progress.md`；`Test/CMakeLists.txt` 及 M0–M5 实际添加的测试；M0 inventory 指明的剩余字符串/路径转换热点。

## Implementation Tasks

### T6.1 — 重跑 M0 audit 和静态规则扫描

1. 使用与 M0 相同的 `rg` 范围与分类维度，统计 `ToWChar/ToChar`、`WString`、`.string()/.wstring()/.generic_string()`，输出 before/after 表。
2. 将每个残留 `WString` 分类为 `Win32/DXC required`、`third-party required`、`legacy public adapter`、`migration follow-up`、`unclassified`；不允许 `unclassified` 直接留到完成。
3. 对于明显重复转换，如 `ToWChar(ToChar(...))` 且可安全消除的路径只做当前阶段的小修；若会触及资源 key 或 ABI，则登记 Known Follow-up，不因收尾重新打开 M3 风险。
4. 搜索 `fs::path(String)`、`.string()`、`ToChar(...).c_str()`、`GetCharFromKeyCode(...)[0]`、`WString_view.substr(...).data()` 的危险模式；每个出现都给出“有理由 / 待处理 / 已修复”标签。

### T6.2 — 全链路 fixture 回归

1. 在 M0 **隔离 fixture** 再运行 Asset load/import/save/rename/move/delete/reopen、watcher reload、Shader include/compile、Script/Blender LiveLink、Editor Output/UI input、Player startup；与旧基线逐字段比对。
2. 特别跑中文/日文/emoji 路径 + 正常 ASCII 工程两套；Unicode 路径运行在 Windows 原生文件系统，原生 API 与 UTF-8 文本转换必须可回放。
3. 补充资源 key 稳定性多次启动测试（至少冷启动、热重载、退出再启动）；确认旧 GUID、依赖、AssetRegistry handle、DDC artifact key 不漂移。
4. 文件系统相关测试必须只修改隔离 fixture。未满足的外部环境前置条件（SDK、GUI、网络共享）明确报告，不跳过并视为通过。

### T6.3 — 编译 / 工具链 / 回归矩阵

1. 执行 `cmake --build --preset build-debug`、新增 smoke、既有 Log/EditorLogService/AssetImportQueue 相关测试，按 M0 发现的原有执行方式运行 Editor/Player smoke。
2. 如项目本就有自动化 batch/headless runner 且能复用，记录其真实 CLI 和输出路径；不要虚构 `--run-tests` 标志能覆盖所有类型测试。只对实际执行的场景记 PASSED。
3. 检查 AiluHeadTool generated reflection files 与源 header 一致，执行重新构建和重复无变更构建，确保 codegen 不会每次产生非预期 diff。
4. 编译成功、测试成功、人工 GUI 验收成功三个状态分别留证，不能互相替代；发现新失败时返回对应阶段修复并重复 M6 全回归。

### T6.4 — 编码转换成本和可维护性检查

1. 只在 M0 已记录相同场景/机器的情况下对比转换次数、Log/Editor 过滤消息的 CPU/alloc（如有）；没有可靠 baseline 不造数据也不自行定不合理性能门槛。
2. 检查 public header 引入的 Windows.h 依赖、含义不清的 implicit conversion、重载数量膨胀及 header-only `static` 导致的代码膨胀；只修明显的局部回归。
3. 检查 `Engine/Ext` 与不相关源文件无批量格式变化，确认不曾自动迁移用户已有 JSON/Asset/Scene。
4. 形成面向 reviewer 的 `What stayed wide and why` 概要（每个 API 家族，不一定逐使用点），并标明仍需清理的 legacy adapter。

### T6.5 — 长期文档、最终回滚/提交记录

1. 在 `Doc/architecture/` 新建简短 `string-encoding-and-paths.md`，包含类型矩阵、UTF-8/UTF-16 错误策略、`Utf8ToPath/PathToUtf8` 用法、Asset URI vs native Path、编码边界正确范例、Unicode text-editing byte offset 原则。
2. 更新 `Doc/architecture/index.md` 对应文档入口，必要时更新 `asset-system.md`、`editor-runtime-boundary.md`，仅描述**已落地且验证**的现状；尚未落地的希望不能写成当前架构。
3. `progress.md` 完整填写每阶段 SHA、运行命令、证据和局限，保留真实 `BLOCKED`/`NOT RUN` 记录；创建清晰的 compatibility summary 和 known follow-ups。
4. 检查 git diff / git status，确认仅涉及预期变更；验收通过后再按原仓库流程将计划移入 `Doc/exec-plans/completed/`。

## Validation — explicit case IDs

| ID | 场景 | 预期 |
|---|---|---|
| FIN-01 | M0 inventory vs 当前 | 所有残留 WString/转换有分类和明确理由 |
| FIN-02 | 旧 assetdb/.alasset/Scene/Prefab | schema 字段与 GUID 不变，能重载 |
| FIN-03 | ResourceMgr mount/GUID/subasset/DDC | 一致，误命中/失踪 0 |
| FIN-04 | 中文/日文/emoji filename | 真实 Windows IO 和 Editor/Player 打开正常 |
| FIN-05 | Shader compile/include/hot reload | 路径命中、依赖 hash、reload 一致 |
| FIN-06 | Log file/Output/Console | 编码、UTF-8 内容与旧消费者兼容策略明确 |
| FIN-07 | Window title/UI Edit/clipboard | Codepoint 安全，中文 emoji 操作通过 |
| FIN-08 | AiluHeadTool codegen/全量 Debug build | 生成结果受控，CMake build exit 0 |
| FIN-09 | 现有测试/自动化回归 | 真实执行的 case 全记录，新增回归 0 |
| FIN-10 | 架构文档、diff、进度/Outcome | 计划完成记录完整，后续债务明确 |

## Acceptance Criteria

- [ ] M0–M5 全部具备 PASS 证据；FIN-01..10 全部按可执行环境完成（不能将 BLOCKED 伪作完成）。
- [ ] UTF-8 是业务文本默认；AssetPath 与 native Path 明确分层；宽字符串只出现在有依据的 boundary/compatibility 场景。
- [ ] 所有高风险兼容性测试记录可复现，旧资产/场景没有未知损伤。
- [ ] 编译、测试、实际 GUI 分项验收，Architecture 文档仅记录落地事实。
- [ ] `progress.md` 的 Outcomes、Next Step、Known Follow-ups、Commit SHA 已结案。

## Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

最终决策总结必须说明“保留的 WString 与例外”，不可宣传 `std::wstring` 全面消失。未验收的子系统如仍存在不确定行为，标记 `BLOCKED` 并返回先前的对应阶段解决；全流程成功才标记最终 `PASSED` 并移动目录。恢复时只读 README、progress、本文件与 M0 inventory；不重新加载所有 milestone。
