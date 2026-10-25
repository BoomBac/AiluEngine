# M5 — Log, Window, Editor & Unicode Text Editing

## Purpose / Scope / Non-goals

将日志、窗口标题、Editor Output/Terminal 和 UI 文本边界收敛为内部 UTF-8；修复 UTF-8 文字输入中“只插入第一个字节”和光标/删除误拆多字节码点的问题。保留 Win32 `*W` 与控制台宽 API。**本轮不重做完整 IME composition UI、字体 shaping/复杂 grapheme 引擎**。

## Architecture Constraints / Baseline

- `LogMessage` 在 `Log.h` 中以 `WString _message` 存消息，而 `_file/_function/_thread_name` 多为 `String`；`Log.cpp` 先将窄消息转宽，`Editor OutputWindow.cpp` 再转回窄。现有 `format_str` 有 string/wstring 双重重载。
- `WindowProps`/`Window::SetTitle/GetTitle` 使用 `WString`，`WinWindow` 原生 API 为宽字符。无需迫使 Win32 接收 UTF-8 char*。
- `Engine/Src/UI/Basic.cpp` 输入路径 `ToChar(Input::GetCharFromKeyCode(...))[0]` 插入第一个字节，并按 `_content.size()`/`_cursor_pos±1` 处理 UTF-8 的 byte index；多字节字符潜在损坏需通过 RED case 验证。
- UI 文本布局与 TextRenderer 已接收 `String`；UTF-8 **存储**已经是主要风格，本阶段重点是消费/编辑语义。

## Target Outcome

- 日志消息内部以 UTF-8 `String` 传输和存储，Log 的窄/宽输入可兼容；由 Appender 在接近输出设备处做最终编码转换，Editor 不再进行宽→窄回转。
- Window 层的公共文字标题 API 可以使用 UTF-8 `String`，到 `SetWindowTextW`/CreateWindowExW 等调用处才编码为 native wide。
- UI 能通过 text event 接收已提交 Unicode 码点，插入、移动、选择、删除**按 UTF-8 code point 边界**操作；真实 Ctrl+C/V Windows clipboard 输出有效 Unicode；现有 ASCII、控制键、快捷键正常。

## Relevant Files

`Engine/Inc/Framework/Common/Log.h`; `Engine/Src/Framework/Common/Log.cpp`; `Editor/Inc/Common/EditorLogService.h`; `Editor/Src/Common/EditorLogService.cpp`; `Editor/Src/Widgets/{OutputWindow.cpp,TerminalWindow.cpp,AssetBrowser.cpp}`; `Engine/Inc/Framework/Common/Window.h`; `Engine/Inc/Platform/WinWindow.h`; `Engine/Src/Platform/{WinWindow.cpp,WinInput.cpp}`; `Engine/Inc/Framework/Events/{Event.h,KeyEvent.h}`（核实当前文件）；`Engine/Src/UI/Basic.cpp`; `Engine/Src/UI/TextRenderer.cpp`; `Test/{LogSmoke.cpp,EditorLogServiceSmoke.cpp}`。

## Implementation Blueprint

### T5.1 — 盘点 Log 结构、输出编码和订阅者

1. 追踪 `LOG_INFO/ERROR` 等宏 → `format_str` → `LogMessage` → Appender → EditorLogService → OutputWindow，记录 `_message` 现有类型和每层转换次数。
2. 查看 `FileAppender` 的 `std::wofstream` 当前磁盘字节编码/locale、ConsoleAppender 的 `std::wcout`、OutputAppender 的 `OutputDebugStringW`；先冻结 ASCII/CJK 旧日志 golden，避免更改文件字节格式导致日志消费者破坏却没有记录。
3. 汇总日志跨线程数据访问/事件注册/回调等生存期，不要在迁字符串的同时修改 LogMgr 全部并发架构。

### T5.2 — LogMessage 内部收敛为 UTF-8

1. 将 `LogMessage::_message`、`ToString` / `ToDetailString` 的**内部**实现收敛到 UTF-8 `String`；`_file/_function/_time_str/_thread_name` 保留 String，LogLevel 的名称改为 UTF-8 文本，减少一次次 `ToWChar`。
2. 允许既有 `LogMessage(WString)` 或宽日志宏继续编译：**仅在宽输入兼容入口** `WideToUtf8` 一次；非法 UTF-16 明确输出编码错误标志或 fallback 的可诊断日志，不能静默空白。
3. `format_str(std::string_view, ...)` 和 `format_str(std::wstring_view, ...)` 可先保留；跨宽/窄格式化所需转换在明确边界执行，不能把 wide 的原生参数传给 `std::vformat` narrow 造成编译歧义。
4. 对旧 `EditorLogRecord`/OutputWindow 的消息存储改为 String；改动到线程间 queue / buffer 时确保 moved/copy 的内容在 callback 返回后仍有效。
5. FileAppender 推荐最终写 UTF-8 bytes（明确 CRLF、BOM/无 BOM、回归工具是否读取），而 console/debugger 到 native API 处用 UTF-16；如果改日志文件格式有兼容要求，必须记录迁移与可读取性测试。

### T5.3 — 日志输出和 Editor Output/Terminal 回归

1. `OutputDebugStringW`、Console UTF-16 API 的转换在 Appender 内统一；Color ANSI escape 序列是 ASCII，不应该误作为非 UTF-8 字节拼接。
2. Editor OutputWindow 的过滤、去重、Copy、导航到 C++ 源文件路径、时间戳/线程名、module level 全部使用 UTF-8 消息；源文件路径经 M2 `Path` 工具转换。
3. TerminalWindow 的任务 working directory 输入是 UTF-8 文本，执行任务时到 ProcessPipe/Windows API 处转换为 native Path/UTF-16；不把其 label/命令行内容与系统路径混为一类。
4. `Test/LogSmoke.cpp`、`Test/EditorLogServiceSmoke.cpp` 增加 CJK/emoji、宽日志兼容、文件输出字节 round trip、跨线程队列基本测试；不能仅测试 Debug Output 目测正常。

### T5.4 — Window Title 迁移（保留 W 边界）

1. 改 `WindowProps` / `WindowFactory` / `Window::SetTitle/GetTitle` 的**新**公共入口接受 UTF-8 `String`，旧 `WString` API 保留可迁移 wrapper（注意 String/WString 不同，可 overload，但虚函数变更风险需评估）。
2. `WinWindow.cpp` 的 `CreateWindowExW`/`SetWindowTextW`/`GetWindowTextW` 字符数组仍为 UTF-16；不要通过 `CreateWindowA` 或依赖系统 ACP。
3. 检查 Editor/Player 标题事件、dock 自绘标题栏、尺寸/焦点事件是否依赖旧 `WindowProps.Title` 结构布局；需要时先桥接而非一次修改虚函数 ABI。
4. 中文/emoji 窗口标题 set/get 应 round-trip；在 Windows GUI 会话里验证真实显示和窗口事件；无 GUI 则 BLOCKED。

### T5.5 — 明确 Unicode 文本事件与输入法提交边界

1. 追踪 WinWindow 消息循环：`WM_KEYDOWN` / `WM_CHAR` / `WM_UNICHAR` / `WM_IME_COMPOSITION` 及现有 Event 路由，确定谁负责生成 text input 事件。**键盘物理键** (keycode) 与**文本输入** (Unicode) 分离：快捷键继续走 KeyEvent，文字输入走新的/已有 TextInputEvent。
2. 在 Windows 消息边界处理 UTF-16 code unit：合法 surrogate pair 组合为 Unicode scalar value；孤立 surrogate 严格忽略并可诊断；重复字符输入时正确发事件，不能把 keycode→单 char 用于多语言输入。
3. 输入法组合态的 preedit/candidate window 本轮不作为必选；至少支持 Windows **提交后的文字结果** 路由到文本编辑器。现有 IME 如果工作正常，必须回归不退化；若无法在执行环境操作输入法，记录 `BLOCKED` 的人工验收。
4. clipboard 优先使用 `CF_UNICODETEXT` 读写 Windows Unicode 文本，与 Engine UTF-8 做合法转换；检查已有 clipboard 帮助函数，尽量复用，不做两套独立 clipboard。

### T5.6 — UTF-8 code point 级编辑操作

1. 明确 `_content` 仍是 UTF-8 字节串。选择统一方案：`_cursor_pos/_select_start/_select_end` 保持 **byte offset，但必须始终位于 UTF-8 code point 边界**。若其他代码现已按 codepoint index 使用它们，则先核实全部调用方再定；不能二者混用。
2. 加 `Utf8::NextCodePointBoundary`、`PrevCodePointBoundary`、`EncodeCodePoint`、`ClampToBoundary` 等小型辅助函数（放在合适公共位置，避免构建巨型 Unicode 库）；接受的 UTF-8 必须先校验合法，非 ASCII 删除不能用 `_cursor_pos-1, 1`。
3. 插入：Unicode scalar → UTF-8 byte sequence，`insert(cursor_byte_offset, encoded_bytes)`，然后 `cursor += encoded_bytes.size()`；Backspace 删除前一个完整码点、Delete 删除下一个完整码点。
4. 左右移动按 codepoint 边界，选中区域端点 clamp 到边界；`IndexFromMouse` / TextLayout 的 position mapping 必须与 `_cursor_pos` 约定一致，如当前返回 glyph index 则显式转换，不能只改键盘 handler。
5. `GetContent` / `SetContent` 对文本提供输入合法性策略：非法 UTF-8 在入口拒绝/替换为合法 U+FFFD，但必须说明结果；不允许在中间产生不完整 UTF-8。
6. 明确限制：单个 Unicode code point 不等于 grapheme；复杂 emoji ZWJ sequence、组合音标是下一专项，当前只要求不把**单个码点**拆坏。

### T5.7 — 验证与阶段收尾

1. 新增 `Test/UnicodeTextSmoke.cpp` 或现有 UI text tests 扩展：通过 text event 直接注入码点，测试 input buffer、cursor、selection、delete；涉及实际窗口消息的案例在 Windows UI session 运行。
2. `Test/LogSmoke`、`EditorLogServiceSmoke`、unicode text、窗口标题/clipboard 全部运行；执行 `cmake --build --preset build-debug`。
3. 检查整个 Editor 中的 `ToChar(record->_message)` 等反复转换是否已经消除；不改尚未验证的复杂字体 shaping。
4. 对无法执行实际中文 IME/剪贴板 GUI case 的环境保持 M5 `BLOCKED`，不可写 `PASSED`。

## Validation — explicit case IDs

| ID | 输入/行为 | 必须成立 |
|---|---|---|
| UI-01 | ASCII/中文/emoji log | LogMessage 内部 UTF-8、输出不丢内容 |
| UI-02 | 旧 `LOG_*(L"...")` | 兼容可编译、日志不乱码 |
| UI-03 | FileAppender log bytes | 选定的编码规范稳定、可由 UTF-8 reader 解析 |
| UI-04 | OutputWindow filter/collapse/copy/navigation | 含 Unicode 字符可操作，不发生截断 |
| UI-05 | Terminal task native working directory | 含中文目录运行/错误路径正确 |
| UI-06 | Window UTF-8 title | Set/Get + 原生 HWND title round-trip，中文显示正常 |
| UI-07 | 插入单个 CJK Unicode 码点 | 写入合法完整 UTF-8 字节串，光标落在边界 |
| UI-08 | 插入 U+1F600 emoji | 完整 4 字节 UTF-8，UTF-16 接收端 surrogate pair 合法 |
| UI-09 | 光标左右、Backspace、Delete | 不拆断 UTF-8 code point，ASCII 语义不退化 |
| UI-10 | 选区、鼠标定位、Ctrl+A/C/V | cursor/selection 边界正确、Windows clipboard 可往返 |
| UI-11 | 提交中文输入法输入 / 快捷键 | committed text 正确插入且 Ctrl 系列不误插入 |
| UI-12 | 非法 surrogate/UTF-8 | 有明确失败/修复策略，不写无效编码 |
| UI-13 | 多线程 Log + Debug 完整构建 | 无新增竞态/悬挂 view，编译/运行通过 |

## Acceptance Criteria

- [ ] UI-01..13 均有实际执行结果，GUI/IME 手工项若受环境限制标为 BLOCKED。
- [ ] Log 内部 `String` 与 Editor output 不再多次往返转码；Windows Appender 仍用正确的原生 API。
- [ ] UI 插入/移动/删除/选区按 UTF-8 边界无损，原有 ASCII、快捷键行为不变。
- [ ] 所有 public ABI 变更有兼容或明确迁移计划；更新 `progress.md` 才能进入 M6。

## Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

特别记录 Log 文件格式变化、窗口虚函数 ABI、TextLayout index 单位和 WM_CHAR/IME 真实行为。复杂 IME composition / grapheme navigation 保留后续专项；目前优先保证**不产生损坏的 UTF-8**。恢复时只读本文件、日志链和文字输入链；不可用人工验证不视为通过。
