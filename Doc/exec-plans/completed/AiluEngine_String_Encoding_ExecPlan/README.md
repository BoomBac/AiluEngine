# AiluEngine 字符编码、路径与 Unicode 边界统一 ExecPlan

> 当前执行状态（2026-10-24）：M0–M2 PASSED；M3 PASSED（用户于 2026-10-24 确认通过；未完成交互验收作为后续项保留），M4 尚未开始，详见 `progress.md` 与 `m3-validation-report.md` 的最新检查点。以下最初规划基线来自 2026-10-23 的源码抽查。
>
> 建议放入仓库：`Doc/exec-plans/active/AiluEngine_String_Encoding_ExecPlan/`。本交付物尚未写入 GitHub 仓库。
>
> **执行入口**：每次只读 `README.md`、`progress.md`、`Current Milestone` 指定的一个 `mX-*.md` 和当前阶段的源码。不要一次加载所有 Milestone。

## Lightweight Agent Execution Contract

1. **一次只执行一个 `Tn.x`**。先确认实际工作树/入口/调用链，再改最少的代码，做当前阶段的局部验证和 `cmake --build --preset build-debug`，记录证据；当前阶段 Acceptance 全通过才进入下一阶段。
2. **源码是真实依据**。本计划是 2026-10-23 的定点检查；实现时对照最新 checkout。如类型/符号位置发生变化，先记录 `file:symbol:current behavior`，只调整当前任务对应实现，不跨阶段扩大重构。
3. **状态不可造假**：只允许 `TODO / IN_PROGRESS / BLOCKED / PASSED`；未运行写 `NOT RUN`，不得用“编译正常”代替 Unicode、旧资产或热重载实测。
4. **尊重原仓库 `AGENTS.md`**：默认构建命令只用 `cmake --build --preset build-debug`；不使用 `build-develop`；普通变量小写下划线、成员 `_lower_snake_case`、静态以 `s` 开头、常量 `kCamelCase`、类型/函数 CamelCase、目标行宽 160；**不**对无关文件格式化。
5. **禁止全仓搜索替换 `WString → String` 或 `L"..." → "..."`**。每个字段和 API 都必须先判明：文本 / 逻辑资产标识 / 原生磁盘路径 / 外部 API，才能迁移。
6. **保护现有用户工程和 dirty changes**：开始前 `git status --short`；不执行 reset、clean 或删除真实 DDC/资源库；测试使用可丢弃 fixture 目录和独立输出。
7. **阶段门禁**：提交、测试、复盘之后才能推进下一个阶段；发现无损转换/旧资产兼容性无法保证时标记 `BLOCKED`，不要借由忽略非法输入继续。
8. **PR 范围**：建议 M0–M2 单独 PR，M3 单独高风险 PR，M4–M6 可逐阶段 PR；严禁一个大提交混合结构迁移、UI 修复、性能优化。

### 可直接给 Codex 的启动指令

```text
在 AiluEngine 仓库执行 Doc/exec-plans/active/AiluEngine_String_Encoding_ExecPlan/README.md。
先读 AGENTS.md、Doc/architecture/index.md、README.md、progress.md 和 progress 中唯一当前的 mX-*.md；只读该阶段有关代码。
一次执行一个 Tn.x：核实源码 → 做最小改动 → 跑本阶段相关测试 → cmake --build --preset build-debug → 记录证据并更新 progress.md。
严格保持 UTF-8 内部字符串、原生 Path、Windows 宽字符串仅边界转换的约定；路径/资产持久格式不得未经证明改变。
当前 Milestone 的 Acceptance 未全通过，不得启动后续 Milestone；无法验证写 BLOCKED/NOT RUN，不能猜 PASS。
不要修改与任务无关的源码、格式、构建选项或第三方代码。
```

## Purpose

消除 AiluEngine 内部由 `String`/`WString` 混用带来的无意义转换和跨层语义混淆，形成可维护的 **UTF-8 内部文本 + 独立逻辑资产 URI + 原生系统 `Path` + 平台边界适配** 契约。同步治理编码/路径正确性问题，而不仅是类型名替换。

## Scope

- `String`/`WString` 的编码合同、UTF-8↔UTF-16 严格转换、明确错误策略和 string_view 长度语义。
- `PathUtils` / `FileManager` / `FileWatchService` 的路径入口及 Unicode/UNC 安全处理。
- `AssetPath`（`engine://`、`editor://`、`project://`）与 `SystemPath`（真实磁盘路径）的语义分离；保持 GUID、资产数据库、依赖和 DDC 正确性。
- 资产序列化、导入器、Shader 依赖、Win32/DX12、Log、Editor/UI 等边界的渐进改造。
- 自动化测试、旧资源数据的可复现回归和长期架构文档更新。

## Non-goals

- 不自研 `String` 容器、Unicode 正规化库、大而全虚拟文件系统；不默认把 `std::string` 改成 `std::u8string`（避免 C++20 `char8_t` 全面传播）。
- 不跨平台移植引擎，也不为了理论纯度移除 Win32/DXC 必需的 `wchar_t`；不改 Shader 编译/渲染算法本身。
- 不更改资产 GUID、URI scheme、现有资产文档 JSON 的字段名和值的编码；不无依据 bump artifact/importer 版本。
- 不自动做 Windows 全 Unicode case folding、NFC/NFD 规范化或完整 IME preedit 候选 UI；若需求出现单独设计。
- 不把 `ResourceMgr` 全面拆成 VFS/registry/importer 新架构；不重做整个 UI 文字布局引擎。
- 不修改 `Engine/Ext` 第三方代码，不把未知第三方 `char*` 输入**假定**成 UTF-8。

## Architecture Constraints

**四种概念，四种边界：**

| 概念 | 推荐类型 | 不变量 / 边界 |
|---|---|---|
| 引擎文本（日志、UI、对象名、JSON、Shader 标识符） | `Ailu::String` = `std::string` | **UTF-8 字节串**；`std::string::size()` 是字节数而非字符数 |
| 逻辑资源 URI | `AssetPath`，阶段完成后基于 UTF-8 `String` | `project://...` 等 scheme，统一正斜杠，与 native filesystem path 不混淆 |
| 操作系统磁盘路径 | `Ailu::Path` = `std::filesystem::path`；最终 `SystemPath` alias | Windows 原生宽路径；不得用 ACP 隐式解码 UTF-8 `std::string` |
| Windows / DXC / COM 外部接口 | `WString` = UTF-16 容器 / `wstring_view` | 在靠近 `*W`/DXC 调用点转换并控制临时对象生命周期 |

具体约束：

1. **UTF-8 构造 `Path` 必须显式转换**：Windows 上不能直接依赖 `Path(utf8_string)`、`.string()`、`.generic_string()` 的编码行为；提供 `Utf8ToPath` / `PathToUtf8`，调用路径明确、失败不静默。
2. **两个层面的路径规范化**：逻辑 URI 用自有 segment/scheme 规则；原生磁盘路径依赖 `std::filesystem` 与平台原生路径规则。不能删除 UNC 的 `//server/share` 根语义；不能误把 `C:` / `//host` 当逻辑 scheme。
3. **运行时 key 不无意改变**：改变 `WString` key 为 UTF-8 后要确认其 equality/hash、字节序列、大小写规则和可能存在的旧缓存/DB 持久键；避免同 GUID 重复注册和热重载丢命中。
4. **持久化数据稳定**：旧 `WString` 序列化本就通过 UTF-8 `String` 写 JSON；保留字段名/格式/内容及读取路径。更改反射类型会影响 generated code、属性类型 ID、Inspector；先测试再改。
5. **明确第三方编码**：DXC/Win32 `W` 为 UTF-16；JSON/glTF URI 为 UTF-8（文件内容层面）；FBX SDK/图像库 `char*` 路径需按其实际 API 合同处理，不能仅把 UTF-8 字节塞进去。
6. **视图与生命周期**：UTF-8↔wide 转换尊重显式长度，不能无条件 `.c_str()`；传给原生 API 的临时宽字符串必须活到调用返回。
7. **错误可诊断**：非法 UTF-8/UTF-16、UTF-8 Path 构造失败、不可映射字符不能默默返回空路径/空名称；由边界负责日志/错误传播，避免错误路径落到工作目录。
8. **文本渲染不等于文本编辑**：UI 使用 UTF-8 只是存储策略；输入、选区、光标、删除不能按任意字节位移。输入基于 Unicode text event，而非键码猜测字符。
9. **Windows 编码环境明确**：MSVC 源文件使用 `/utf-8`（需核实现有设置）；`UNICODE/_UNICODE` 不意味着 `std::string` 自动变为 UTF-8。
10. **阶段间保持可编译**：新增兼容 overload/adapter 可以暂时保留旧签名；每个阶段完整验收后逐步迁移，禁止同时改变持久格式、key 表达与 UI 输入。

## Baseline（源码静态观察，未运行验证）

| 文件 / 现状 | 静态事实或待复核风险 |
|---|---|
| `Engine/Inc/Framework/Core/String.h` | 已有 `String`、`WString` 和 View 类型别名，但没有文档化编码合同 |
| `Engine/Inc/Framework/Common/Utils.h` | `ToWChar` / `ToChar` 使用 `CP_UTF8`，但依赖 NUL 结尾，转换失败返回空串；`StringUtils::Equal` 的大小写分支行为值得核查 |
| `Engine/Inc/Framework/Common/Path.h`, `Engine/Src/Framework/Common/Path.cpp` | `Parent`、`ExtractAssetPath`、`GetFileName`、Format 等宽/窄重复；斜杠去重可能损伤 UNC；`GetFileName(string_view)` 的 `.data()` 使用需要边界测试 |
| `Engine/Inc/Framework/Common/ResourceMgr.h` | `using AssetPath = WString; using SystemPath = WString;`；`ResourcePoolContainer = Map<WString, Ref<Object>>`；scheme、mount/database 路径也使用宽字符串 |
| `Engine/Inc/Assets/Asset.h` | `_asset_path`、`_addi_info`、`_external_asset_path` 为 `WString`；构造函数传 `WString` |
| `Engine/Inc/Framework/Common/FileManager.h` | 文件操作大多接收 `WString`；需区分路径与文件内容编码 |
| `Engine/Inc/Framework/Common/FileWatcher.h` | 已用 `std::filesystem::path` 监听，但 `FileChangeEvent` 回传宽路径，reload/dispatcher key 也为宽串 |
| `Engine/Src/Objects/SerializeSpecializations.cpp` | `WString` 序列化时 UTF-8 转换进 `String`，保留既有 JSON 格式是可能的；实际必须实测 |
| `Engine/Inc/Framework/Common/Log.h` / `Log.cpp` | LogMessage 消息存储 `wstring`，其余元数据多为 `string`，Editor Output 会再转换回 UTF-8 |
| `Engine/Inc/RHI/DX12/D3DShaderCompiler.h` | filename 为 `wstring`；entrypoint/target 为 `string`；这种边界混用本身合理 |
| `Engine/Src/UI/Basic.cpp` | `ToChar(...)[0]` 插入第一个 UTF-8 字节、光标/删除按字节移动，非 ASCII 输入存在明确代码层风险（尚未运行复现） |
| `AGENTS.md` / `Test/CMakeLists.txt` / `CMakePresets.json` | 现有独立 smoke test 模式；项目规定 `cmake --build --preset build-debug`，不得私自换 develop 构建 |

基线具体链接（以当前 master 为入口）：

- <https://github.com/BoomBac/AiluEngine/blob/master/Engine/Inc/Framework/Core/String.h>
- <https://github.com/BoomBac/AiluEngine/blob/master/Engine/Inc/Framework/Common/Utils.h>
- <https://github.com/BoomBac/AiluEngine/blob/master/Engine/Src/Framework/Common/Path.cpp>
- <https://github.com/BoomBac/AiluEngine/blob/master/Engine/Inc/Framework/Common/ResourceMgr.h>
- <https://github.com/BoomBac/AiluEngine/blob/master/Engine/Src/UI/Basic.cpp>

## Target Outcome

- 普通业务字符串明确为 UTF-8；能追踪所有 wide 使用场景的**理由**，不再在 Engine/Editor 内来回做无意义转换。
- 所有真实系统路径使用原生 `Path`（或受控过渡 adapter），所有逻辑 Asset URI 按 UTF-8 key 稳定表示；支持中文、emoji 文件名及 UNC 路径。
- 原有工程中的 GUID、Asset Document/Scene/Prefab、Shader 依赖、DDC/Artifact、Editor Import/Reload 行为不变；没有 silent missing asset。
- Windows/DX12 原生边界保留必要 UTF-16，第三方 API 按已验证合同适配。
- 日志和 UI 文本内部统一 UTF-8；文本输入不会写入不完整 UTF-8 字节；有真实可执行的 Unicode 测试和旧工程回归记录。
- 形成长期 `Doc/architecture/` 编码路径约定，新增模块遵循规则而不再扩大混用。

## Relevant Files

**必须由当前实施代理核实最新路径和调用点；优先核查下列入口。**

- Core: `Engine/Inc/Framework/Core/String.h`; `Engine/Inc/Framework/Common/Utils.h`; `Engine/Src/Framework/Common/Utils.cpp`。
- Paths/IO: `Engine/Inc/Framework/Common/{Path.h,FileManager.h,FileWatcher.h}`; `Engine/Src/Framework/Common/{Path.cpp,FileManager.cpp,FileWatcher.cpp}`。
- Assets: `Engine/Inc/Assets/{Asset.h,AssetDocument.h,AssetArtifact.h,DerivedDataCache.h}`; `Engine/Inc/Framework/Common/ResourceMgr.h`; `Engine/Src/Framework/Common/ResourceMgr.cpp`。
- Persistence: `Engine/Src/Objects/SerializeSpecializations.cpp`; `Engine/Inc/Objects/JsonArchive.h`; `Engine/Src/Project/ProjectManager.cpp`；反射头与对应 generated 文件。
- Import/Shader: `Engine/Src/Framework/Parser/{GltfParser.cpp,FbxParser.cpp}`; `Engine/Src/Assets/{AssetHandlers.cpp,TextureImporter.cpp}`; `Engine/Inc/Render/ShaderDependencyPath.h`; `Engine/Inc/RHI/DX12/D3DShaderCompiler.h`。
- Platform/UI/Log: `Engine/Inc/Framework/Common/{Window.h,Log.h}`; `Engine/Src/Framework/Common/Log.cpp`; `Engine/Src/Platform/WinWindow.cpp`; `Engine/Src/UI/Basic.cpp`; `Engine/Src/UI/TextRenderer.cpp`; `Editor/Inc/Common/EditorLogService.h`; `Editor/Src/Widgets/{OutputWindow.cpp,AssetBrowser.cpp}`。
- Build/test/doc: `AGENTS.md`; `CMakePresets.json`; `Test/CMakeLists.txt`; `Test/LogSmoke.cpp`; `Test/EditorLogServiceSmoke.cpp`; `Doc/architecture/{index.md,asset-system.md,reflection-codegen.md,editor-runtime-boundary.md}`。

## Milestones

| Stage | 仅在执行时打开的文件 | Goal | 独立验收门禁 |
|---|---|---|---|
| M0 | `m0-audit-baseline.md` | 全仓路径/编码使用清单 + fixture + 测试运行基线 | AUD-01..06，构建和可复现基线 |
| M1 | `m1-encoding-core.md` | 字符编码公共转换基础、非法输入语义 | ENC-01..10，UTF round trip 与错误测试 |
| M2 | `m2-path-file-boundary.md` | Native Path 工具、路径规范化与文件 IO 过渡接口 | PATH-01..12，UNC/中文/编码失败安全 |
| M3 | `m3-asset-resource-migration.md` | 逻辑资产 URI/资源 key/序列化迁移 | AST-01..14，旧资产/缓存/GUID/依赖/热重载 |
| M4 | `m4-import-shader-integration.md` | Importer、Shader、插件和第三方路径桥接 | IMP-01..10，依赖重载、中文路径 Shader/模型 |
| M5 | `m5-log-editor-ui.md` | Log/Window/Editor UTF-8、Unicode 编辑操作 | UI-01..13，Unicode 输入、粘贴与日志正确 |
| M6 | `m6-regression-closure.md` | 完整回归、替换剩余无意义转换、文档收尾 | FIN-01..10，跨模块对比与收尾 |

依赖 `M0 → M1 → M2 → M3 → M4 → M5 → M6`，不并行跨越；每个文件有 `Tn.x` 级详细实现指导，拆分为可验证的微步骤。

## Current Milestone

M0, M1, and M2 implementation and acceptance are complete in the working tree. M3 is the next gated stage; the
initial M0 planning status below is historical.

`M0 — Audit & Baseline`；状态 `TODO`；开始前记录本机 SHA、工作树和可用测试环境，先读 `m0-audit-baseline.md`。

## Progress

唯一执行状态在 `progress.md`。各阶段初始化均为 `TODO`，**尚无实现、构建或运行结果**；示例步骤不构成成功证据。

## Decision Log

- **D001**：内部文本 UTF-8；保留 `String=std::string` 而不是传播 `std::u8string`。
- **D002**：逻辑 `AssetPath` 用 UTF-8，系统路径使用原生 `Path`；实际修改延后到 M3，前置 M1/M2 adapter 和测试。
- **D003**：`WString` 在 Win32/DXC 等边界合法；不以“零宽字符串”为验收指标。
- **D004**：持久化 schema / GUID 优先；不强制迁移旧资产文件，不无证据改变缓存算法/版本。
- **D005**：Unicode text editing 修复属于 M5，必须在不破坏 ASCII 基线的前提下按字符边界操作。
- **D006**：M0 全仓检查作为分类依据，静态疑似 bug 和运行时实际复现分开记录。

## Surprises & Discoveries

- 原仓库已具备大量 UTF-8 `String` 使用与专用 `Path` alias，问题不是缺类型而是缺**统一语义与边界**。
- `FileWatchService` 内部已使用 `std::filesystem::path`，可以优先复用；ResourceMgr/Asset 是本次风险最高的路径 key 迁移点。
- `StringUtils::Equal` 参数与 `case_insensitive` 分支值得核查；不把它与本轮主任务无关地直接修复。
- `AGENTS.md` 使用 Debug build-only 默认验证规则；`CMakePresets.json` 在仓库里有固定盘符配置，实际执行机器需先确认能否使用，不能自行改成其它 preset 绕过。

## Validation

1. 每阶段最小测试独立可运行；`cmake --build --preset build-debug` 记录真实退出码、目标、关键错误；本交付物未在用户 Windows 环境构建。
2. Unicode fixture 必须覆盖 ASCII、简体中文、日文、emoji、内嵌 NUL、非法 UTF-8、非法 surrogate、中文/emoji 路径、UNC、dot segment、尾部 `/`、scheme URI。
3. 字节级 JSON fixture / GUID / dependency / cache-key（若当前持久化）在迁移前后比较；未经确认不可自动“修复”已有旧资产格式。
4. Windows 文件 IO、Editor/Player、Shader、FBX/glTF、热重载、跨线程 watcher、Output/Terminal、UI 输入按阶段测；无法运行时 `BLOCKED`，不伪报。
5. 每个阶段记录 `Test Case ID | fixture | command | result | evidence | SHA`；显式区分编译、自动化运行和人工 UI 验收。
6. 若新增测试不需要 GPU，优先构建/运行 standalone smoke；无需为基础编码测试启动 DX12 Editor。

## Known Follow-ups

- 全面 IME Composition/候选窗口/复杂字素（grapheme cluster）正确文本编辑可单独规划，M5 首先保护已提交字符、surrogate pair、合法 UTF-8 与不拆分码点。
- 可选：强类型 `AssetPath` 类替代 alias、原生 path comparer、国际化 case folding/NFC、跨平台文件系统、UI grapheme-aware selection，均不作为无条件范围扩张。
- 可选：profiling 证明有瓶颈后才优化转换缓存/分配次数；不要预先引入字符串池。

## Outcomes

**尚未实施**。计划文档完成并非代码完成；所有 Milestone 初始 `TODO`。实际结束时由实施代理填写兼容性证据、提交、收益和遗留限制。

## Resume Protocol

1. 从 `AGENTS.md`、本 `README.md`、`progress.md`、**当前一个** `mX-*.md` 恢复，不重读所有后续文件。
2. 运行 `git status --short`、`git rev-parse HEAD`，核对上次记录的 SHA/dirty changes 和当前任务 ID。
3. 仅搜索当前阶段的符号与调用链；源码不同于计划时记录差异和 Decision Log，避免机械套补丁。
4. 运行当前 `Tn.x` 的单测 + `cmake --build --preset build-debug`，成功/失败和未执行的验证分别记录。
5. 当前阶段全部 Acceptance 都有**实际证据**后才写 `PASSED`，然后更新 Current Milestone / Next Step。
6. 若阻塞，保留可安全恢复的状态，记录最小复现、已改文件、失败命令和下一操作，不假装完成。
7. 整体完成后根据 `AGENTS.md` 移至 `Doc/exec-plans/completed/`，稳定约定写入 `Doc/architecture/`。
