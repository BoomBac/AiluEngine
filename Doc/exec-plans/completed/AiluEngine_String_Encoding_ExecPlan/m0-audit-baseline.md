# M0 — Audit, Contract & Baseline

## Purpose / Scope / Non-goals

本阶段**不改业务字符串类型**，只建立完整边界清单、旧工程回归样本和可执行测试基线。目标是让后续阶段“证据驱动迁移”，而不是盲目消除 `WString`。不创建全局“万能路径类”，不调整存储格式。

## Architecture Constraints / Baseline

- `AGENTS.md`、`Doc/architecture/index.md`、`asset-system.md`、`reflection-codegen.md` 是入口；源码版本以执行机 HEAD 为准。
- 已抽查发现 `AssetPath/SystemPath=WString`、ResourceMgr 以 `WString` 做 key、LogMessage 宽消息、UI `ToChar(...)[0]`；未验证真实影响。
- 分类必须覆盖：`UTF8_TEXT`、`LOGICAL_URI`、`NATIVE_PATH`、`WIN32_UTF16`、`DXC_IDENTIFIER`、`THIRD_PARTY_UNKNOWN`、`BINARY_BYTES`，不是“一种 WString 一刀切”。

## Target Outcome

输出可查询的调用矩阵、原始 asset/scene golden fixtures、初始 build/test 运行记录、改动影响面清单。后续阶段可以按独立 case ID 做回归。

## Relevant Files

`AGENTS.md`; `CMakePresets.json`; `Test/CMakeLists.txt`; `Engine/Inc/Framework/Core/String.h`; `Engine/Inc/Framework/Common/{Utils.h,Path.h,FileManager.h,FileWatcher.h,ResourceMgr.h,Log.h}`; `Engine/Inc/Assets/{Asset.h,AssetDocument.h}`; `Editor/*`; `Player/*`; `Plugins/*`; `Doc/architecture/{asset-system.md,reflection-codegen.md}`。

## Implementation Tasks

### T0.1 — 固定环境与审计边界

1. 运行 `git status --short`、`git rev-parse HEAD`、`cmake --list-presets`；在 `progress.md` 填写 SHA、工作树、Windows/MSVC、preset 可用性。不要更改已有用户改动。
2. 读取最近的架构文档与以下入口的签名和调用图：`ResourceMgr::NormalizeAssetPath`、`GetResSysPath`、`GuidToAssetPath`、`GetAsset`、`FileManager::ReadFile/WriteFile`、`PathUtils::GetFileName`。
3. 用 `rg` 定位 `String/WString/std::string/std::wstring`、`ToWChar/ToChar`、`wstring/string/generic_string/u8string`、`CreateFileA/W` 等热点；结果只统计 `Engine/Inc,Engine/Src,Editor,Player,Plugins,Test` 自有代码，排除 `Engine/Ext`、generated、.artifacts、build。
4. 建立 `TestArtifacts/string-encoding/audit/` 或同等 gitignored 文件存储审计矩阵（示例字段 `file;symbol;public_api;current_type;semantic_category;encoding_source;consumers;persisted;target_type;stage;risk`）。没有证据不能将未知第三方标为 UTF-8。
5. 统计未分类项目/转换调用数量作为**基线**；后续使用相同范围比较；目标是识别“无意义内部转换”而非追求所有 `WString` 消失。

### T0.2 — 生命周期和持久化风险地图

1. 找到 `_asset_looktable`、`_asset_db`、`ResourcePoolContainer`、mount/database、subasset、DDC 的写入/读取和所有 key 正规化路径。
2. 追踪 `Asset::_asset_path`、`_addi_info`、`_external_asset_path`：逐字段标记是否“URI / 原生路径 / 其它文本 / 混合”，**不得凭字段名决定**。
3. 追踪 `AssetDocumentHeader`、`ProjectDescriptor`、Scene/Prefab、Asset Registry、JSON/`WString` 反射序列化，并标明旧资产里哪些字段受类型元数据影响。
4. 检查 `FileWatchService` callbacks、ShaderDependencyPath、ScriptSystem、BlenderLiveLink、Player config 的路径 key 和使用线程。
5. 记清 Win32 与 DXC 的真实 API 字符集；第三方 API（FBX SDK、TinyEXR、stb、glTF）独立登记 encoding assumption。

### T0.3 — 创建隔离 golden fixture（**只拷贝、不修改用户资产**）

1. 在临时/测试工程建立最小 `project://`、`engine://`、`editor://` 资源 URI fixture；记录正常的 asset GUID、名称、依赖、assetdb 命中、cache-key。
2. 增加文件名样本：`ascii.txt`、`中文_日本語.txt`、`emoji_😀.txt`（机器 FS 支持时）、包含空格/非 ASCII 文件夹、深层相对路径；准备 UNC 形式的**纯文本规范化**测试，无远端共享时不要声称进行了 UNC 实际 IO。
3. 保留一份已存在的 `.alasset`、scene/prefab/document 原始字节 golden；读取再写到隔离目标，比较稳定字段和值、GUID、依赖，不要求全 JSON 字节级相等（除非序列化稳定顺序已验证）。
4. 对 2 个（至少一个含中文文件名的）资源记录导入、重开、hot reload、DDC 命中基线；环境不能运行则写 `BLOCKED` 和原因。
5. fixtures 不得存储用户个人路径、真实私密项目数据；规范化为可复制的测试资产或数据生成脚本。

### T0.4 — 建立可运行 smoke 入口

1. 检查 `Test/CMakeLists.txt` 和 `Test/LogSmoke.cpp` 风格；可新增暂时只记录当前事实的 `Test/StringEncodingSmoke.cpp`、`Test/PathEncodingSmoke.cpp`、`Test/AssetPathSmoke.cpp`，名称与连接方式遵循现有 target 模式。
2. 用独立 process 的非破坏性临时 fixture；一个 case 失败应显式返回非零并指出 case ID。禁止测试误写到默认 Engine/用户项目目录。
3. 创建 `AUD-*` fixtures：旧转换 API 对普通 ASCII、非 ASCII、空字符串的行为；路径 UNC 与 `GetFileName(string_view)` 的风险先判明（测试不触发随机内存访问，边界尽量用安全构造或 sanitizer）。
4. 对发现的 bug 先记录 RED repro，不跨阶段大改；若某 case 当前预期失败，使用 baseline `KNOWN_FAIL`，不要写为 PASSED。

### T0.5 — 验证与基线结论

1. 执行本阶段最小 smoke 目标的测试二进制（由当前配置确认真实路径和 CLI）及 **`cmake --build --preset build-debug`**；记录退出码、失败 target、截图/日志位置。
2. 形成 `migration-inventory.md`（建议存在当前计划的 `TestArtifacts/` 或少量索引内），每个公共 API 附来源、目标类型、调用方和所需适配；评估会发生反射/存盘变化的项目。
3. 将所有 `KNOWN_FAIL` 转换为之后 Milestone 的 case ID；将相应引用填入 `progress.md`，验证准则不要在以后偷偷更改。

## Validation — explicit case IDs

| ID | 输入与运行 | 通过判据 |
|---|---|---|
| AUD-01 | 执行 `git status` / SHA / presets 探测 | 环境和 dirty changes 准确留存 |
| AUD-02 | 全仓自有代码检索与分类 | 各高风险系统有 key/持久化/encoding 来源字段；未知标 UNKNOWN |
| AUD-03 | 旧 asset/scene golden | 保留可复现样本、读取链及既有 GUID/依赖 |
| AUD-04 | Unicode 路径 fixture | ASCII、CJK、emoji、UNC 测试定义完整；运行条件/阻塞记清 |
| AUD-05 | 最小 smoke + `cmake --build --preset build-debug` | 每个运行项有真实命令/退出码；known failures 单独列 |
| AUD-06 | 变更清单和下一阶段契约 | M1 不触及资源持久化；所有未来改动有阶段归属 |

## Acceptance Criteria

- [ ] AUD-01..AUD-06 均有可复现证据；无环境时不能伪造 PASSED。
- [ ] 高风险文件有明确 owner、输入类型、输出编码与兼容策略。
- [ ] 本阶段除测试/报告外不改变业务行为；运行构建能区分旧问题与新问题。
- [ ] `progress.md` 已记录 SHA、发现、验证、阻塞和 `T1.1` 接续入口。

## Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

## M0 execution result

M0 acceptance is complete on `2026-10-23` at source revision `8961d3c145e0b2668af300b6d27a42bda704eb6f` plus the
working-tree M0 changes. AUD-01..AUD-06 have reproducible evidence in `progress.md`, `migration-inventory.md`,
`audit-matrix.csv`, the two fixture JSON files, and `StringEncodingSmoke`. The next gated milestone is M1 `T1.1`.
The direct wide-path `FileManager::WriteFile` trial blocked and remains a scoped M2 follow-up; it is not represented as
a passing M0 IO result.

阶段中新发现和反例 append 到 `progress.md`，审计列表可独立存档。本阶段不宣称解决任何编解码缺陷。恢复时只读 README、progress、本文件及本阶段源码。**门禁未通过不进入 M1**。
