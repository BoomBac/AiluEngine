# M2 — Path Semantics, Native File I/O & Watcher Boundaries

## Purpose / Scope / Non-goals

让物理磁盘路径安全地走 `std::filesystem::path`，增加可安全接收 UTF-8 的边界函数，修复路径字符串处理中的可复现错误；**不**在此阶段修改 ResourceMgr 的资产 key 类型或旧资产格式。

## Architecture Constraints / Baseline

- `using Path = std::filesystem::path` 已存在于 `Framework/Common/Path.h`；Windows `Path::native()` / `.wstring()` 承载 UTF-16。
- 现有 `FormatFilePath` 同时替换反斜杠和删除重复斜杠，可能损伤 UNC；`GetFileName(string_view)` 构造方法对非零终止 view 值得修复。
- `FileManager` public API 目前接收 `WString`，可以在不破坏旧调用的前提下**增加** `Path` overload；Watcher 内部部分原本已使用原生 path。

## Target Outcome

有明确 `UTF-8 <-> native Path` 转换工具、只处理逻辑 URI 的安全规范化工具、以 Path 为主的 FileManager/Watcher 入口（旧 API adapter 保留）。中文/emoji 路径 IO、UNC 根和 `..` 拒绝行为可由测试证明。

## Relevant Files

`Engine/Inc/Framework/Common/{Path.h,FileManager.h,FileWatcher.h}`；`Engine/Src/Framework/Common/{Path.cpp,FileManager.cpp,FileWatcher.cpp}`；`Engine/Inc/Framework/Core/StringEncoding.h`；`Test/PathEncodingSmoke.cpp`；`Test/CMakeLists.txt`。

## Implementation Tasks

### T2.1 — 区分原生路径与逻辑资源 URI

1. 检查 `PathUtils::*` 重载和所有调用方，画清数据流：`String UTF-8 → native Path`、`WString UTF-16 → native Path`、`project://foo → ResourceMgr path resolve → native Path`。
2. 固定逻辑资源 URI 三种 scheme：`engine://` / `editor://` / `project://`；本阶段只**实现独立 helper / 测试**，不替换 ResourceMgr 现有 Normalize。
3. 明确逻辑 URI 的大小写规则以**保持现有行为**为准；不把所有 Unicode 字节传给 `std::tolower`，不折叠 Unicode 大小写。
4. 物理路径与逻辑路径不能同名默认隐式构造；只有命名转换函数能进入跨语义边界。

### T2.2 — Native Path UTF-8 构造/输出

1. 在 `PathUtils` 添加无歧义操作（与已有名字冲突时改名并记录）：`TryPathFromUtf8(StringView, Path&, ... )` 与 `TryPathToUtf8(const Path&, String&, ... )`。
2. Windows 上 `TryPathFromUtf8` 必须先 `Utf8ToWide` 再构造 `Path(wide)`；反方向取 `path.native()` / `.wstring()` 后 `WideToUtf8`，不要使用含义依赖 active codepage 的 `path.string()`。
3. 路径 reject `embedded NUL`、非法 UTF-8；大小写、尾部空格、设备名、Windows namespace 语义应交由文件系统/专门检查，不能简单地 trim 所有 Unicode 字节。
4. C++20 `std::u8string` 的 `char8_t` 不能直接隐式赋给 `String`，只有明确 UTF-8 bytes conversion 可用；不要用 `Path(utf8_string)` 偷渡 locale 依赖。

### T2.3 — 路径规范化（两个独立策略）

1. `std::filesystem::path::lexically_normal` 仅用于原生路径词法操作；对 `relative_path / "..."` 需要具体 base root 时再 canonical 化，不能将系统路径规范化结果当作 project URI。
2. 针对 `NormalizePathSeparators` 修复可复现的 UNC/设备路径破坏；推荐尽量改用 native `Path` 实现，而非双斜杠字符串替换；保留 `//server/share` 的初始双斜杠，拒绝破坏 `\\?\` 的 namespace 语义。
3. `GetFileName(StringView)` / `GetFileName(WStringView)` 改成显式长度构造 `String(view.substr(...))`；修复扩展名定位在父目录而非 filename 的错误；测试 `.hidden`、`name`、尾斜杠。
4. 逻辑 Asset URI 将 scheme 部分原样识别，segment 去除多余 `.`，拒绝越出逻辑根的 `..`，但不改变已合法值中的文字编码；具体旧 scheme 行为若与新建议冲突先放回 M3 决策。
5. `IsSystemPath` 不得只依据第 2 个字符是否 `:` 作 Windows 通用绝对路径判断：增加 `Path` 专用判定且保留旧 adapter 直到调用迁完；区分 drive-relative `C:folder` 与 `C:\folder`。

### T2.4 — FileManager 的 `Path` 原生重载

1. 对目录操作、存在性、创建/删除/复制、读取/写入先建立 `Path` 核心重载；旧 `WString` 版本转发 `Path(wide)`。注意 `WriteFile(path, bool, String data)` 的 data 是 **UTF-8 字节内容**，不是路径类型。
2. 用 `std::ifstream/std::ofstream` 的 `Path` 构造，避免 windows locale 对 char* 路径的影响；返回值/错误既有语义尽量保留。
3. 明确 Text/Binary：读取 `String` 不自动 UTF-8 转码，文件真实字节保持原样；读取 `WString` 旧语义需先调查并测试，不要简单与 UTF-8 等同。
4. 对外不要新增二义性的重载（尤其 `const char*` 自动构造 Path）；遇到调用歧义用具名函数或显式转换解决。

### T2.5 — Watcher/Dispatcher 过渡边界

1. 现有 `FileWatchService` 的 native Path 存储和 `PollChanges` 路径来源保留；若可不破坏调用链，增加 `Path` 形式事件或显式 adapter，**本阶段仍可保留旧 WString event ABI**。
2. 路径 key 的 separator / 大小写规则与 ResourceMgr 兼容；不要先改 watch key 后不改 lookup key，造成热重载静默失效。
3. 在临时目录执行新增、修改、改名、删除四步并 Poll；对中文/日文路径要能还原正确文件名。

### T2.6 — 运行验证与收尾

1. 新增 `Test/PathEncodingSmoke.cpp`，使用临时目录并在结束后仅清理自己的 fixture；不依赖网络共享的 UNC 可只做规范化检查。
2. 运行相关测试，执行 `cmake --build --preset build-debug`；记录旧 API 仍能成功被链接。
3. 保存 `PATH-*` 结果，列出暂时未迁移的 `FileManager WString` / watcher 接口及下一阶段所属。

## Completion Evidence

- Status: `PASSED` on 2026-10-23.
- `PathEncodingSmoke.exe` exited `0` and covers PATH-01..12, including native UTF-8 Path conversion, Unicode file I/O,
  UNC/device/path semantics, logical URI normalization, watcher add/modify/rename/remove, Dispatcher compatibility, and
  legacy `WString` FileManager adapters.
- `cmake --build --preset build-debug` exited `0` and produced
  `F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe`.
- ResourceMgr AssetPath/SystemPath aliases and persistent asset keys were intentionally not migrated in M2; that work is
  deferred to M3.

## Validation - explicit case IDs

| ID | 场景 | 预期 |
|---|---|---|
| PATH-01 | UTF-8 CJK/emoji → Path → UTF-8 | Byte-wise 相等且无 ACP 损失 |
| PATH-02 | 非法 UTF-8/内嵌 NUL → Path | 失败，不创建意外文件 |
| PATH-03 | UTF-8 中文/emoji 文件名写-读-删 | 存在、内容完全一致 |
| PATH-04 | `\\server\share\a` / `//server/share/a` | UNC 根语义不被合并掉；无共享时不宣称 IO 成功 |
| PATH-05 | `\\?\C:\...` 设备 namespace | 不经过破坏性 replace/trim |
| PATH-06 | `C:\dir`、`C:dir`、`C:/dir` | 不混淆绝对路径与 drive-relative |
| PATH-07 | `GetFileName` 非零终止 StringView | 不越界、不读入旁边字节 |
| PATH-08 | `.hidden` / `file.ext` / 带点父目录 | filename 和 extension 处理正确 |
| PATH-09 | `project://...` 等合法 URI | scheme 与 segment 符合旧 contract |
| PATH-10 | URI 越根 `..`、错误 scheme | 不构造逃逸 project 根的系统路径 |
| PATH-11 | watcher 新增/修改/删除/改名中文文件 | 与旧 API 兼容、事件正确（能力不支持的操作记录阻塞） |
| PATH-12 | 旧 FileManager 调用 + Debug 全量构建 | 无新增签名歧义，原行为保持 |

## Acceptance Criteria

- [ ] PATH-01..12 有可运行结果和证据；不可能的 UNC 网络 IO 标注清楚是否只做词法测试。
- [ ] 所有 UTF-8 → native Path 入口都先做显式编码转换，不依赖系统当前 ACP。
- [ ] 旧 ResourceMgr/AssetPath key 尚未替换，现有资源编译和 smoke 不退化。
- [ ] `progress.md` 记录最新 public adapter 清单，并推进 `T3.1` 前完成验收。

## Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

发现与既有资源 URI 不一致的 Normalize 规则时在 `progress.md` 标明原行为、冲突样本和缓解办法，交给 M3 统一 key 迁移决策。恢复只读取本文件、当前 IO 实现及测试；未通过 PATH cases 不进入 M3。
