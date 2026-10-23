# M1 — UTF-8 / UTF-16 Conversion Core

## Purpose / Scope / Non-goals

建立平台边界可重复使用、尊重长度、严格校验、错误可识别的 UTF-8↔UTF-16 转换工具；不改变资源路径 key、UI 光标机制、资产持久化。不设计自有字符串类。

## Architecture Constraints / Baseline

`String=std::string`、`WString=std::wstring`；Windows `wchar_t` 为 UTF-16 code unit。当前 `Utils.h` 中 `ToWChar/ToChar` 调 `CP_UTF8` 且失败返回空，不能区分输入为空与非法数据。项目 C++20；不要要求 C++23 `std::expected`。

## Target Outcome

新增纯净的编码工具（建议 `Engine/Inc/Framework/Core/StringEncoding.h` + `Engine/Src/Framework/Core/StringEncoding.cpp`；若现有目录/CMake 不合适由执行机核实），能安全处理 UTF-8/UTF-16，错误有类型，`ToChar/ToWChar` 只是过渡 adapter；测试不依赖 Editor/GPU。

## Relevant Files

`Engine/Inc/Framework/Core/String.h`; `Engine/Inc/Framework/Common/Utils.h`; `Engine/Src/Framework/Common/Utils.cpp`; `Engine/CMakeLists.txt`（若存在实际构建入口）；`Test/CMakeLists.txt`; `Test/StringEncodingSmoke.cpp`（新增）。

## Implementation Tasks

### T1.1 — 定义无歧义 API（只加不删）

1. 在 `String.h` 附近明确 `String = UTF-8 bytes`、`WString = UTF-16 on Windows`、`StringView = byte view`；保留原 alias ABI。
2. 增加显式返回成功/失败的公共接口；建议下述 C++20 风格，可根据现有 `Result`/`Error` 约定收敛，不得采用空串表示失败：

```cpp
namespace Ailu
{
    enum class EStringConversionError : u8
    {
        kNone,
        kInvalidSequence,
        kInputTooLarge,
        kPlatformFailure
    };

    AILU_API bool Utf8ToWide(StringView utf8, WString &out_wide, EStringConversionError *out_error = nullptr);
    AILU_API bool WideToUtf8(WStringView wide, String &out_utf8, EStringConversionError *out_error = nullptr);
}
```

3. 定义原子输出语义：成功时完整替换 `out_*`，空输入成功且输出空；失败时**不产生部分结果**（选择保持原输出或清空其一，写入契约和测试；推荐清空，以免调用方误用旧值）。
4. 原始字符序列**可以**含 `\0`，转换接口尊重 view 长度；路径接口将在 M2 禁止嵌入 NUL。

### T1.2 — Windows 实现与错误语义

1. Windows 走 `MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, int_length, ...)`、`WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, ...)`（在支持这些 flag 的 Windows 环境核实）。
2. 转换前检查 `size() <= INT_MAX`；使用显式输入长度而不是 `-1`；先测量、再分配、再转换，检查两次返回值；区分 size==0 的空输入。
3. 对 UTF-8 不合法的 overlong、缺失 continuation、surrogate code point、不合法 4 字节编码返回失败；对孤立 UTF-16 high/low surrogate 返回失败；不能替换成 `?` 或 U+FFFD 后算成功。
4. 只在 Windows 适配的 `.cpp` 中 include `<Windows.h>`；`StringEncoding.h` 不能让 Engine/Core 无故依赖 Win32 头。项目当前只支持 Windows 时，非 Windows 编译策略可显式封闭/说明，不必实现完整跨平台层。
5. 临时构造避免每字符堆分配，执行重用与早返回；不要用 `wstring_convert` / `codecvt`。

### T1.3 — 兼容旧转换入口

1. 保留 `ToWChar(const char*)`、`ToWChar(const String&)`、`ToChar(const wchar_t*)`、`ToChar(const WString&)` 供旧代码编译；内部委派新接口。
2. 标注它们的失败语义与过渡属性，迁移后避免新代码继续调用模糊接口；不能因旧 API 的 empty fallback 让文件操作/资源查找绕过错误检查。
3. 可增 `Utf8ToWide(StringView)` 的 `optional` convenience overload，但不能与 bool API 导致含糊重载；不要为全部类型加隐式构造或宏。
4. 检查 `StringUtils::Equal` 的布尔语义与调用方，如果确属 bug，增加独立 RED case 后在 M1 小范围修复；若调用方依赖旧行为，记录风险并单独决策。

### T1.4 — 新增独立测试覆盖

1. 参照 `Test/LogSmoke.cpp` 接入单独测试 target。必要时在 CMake 里设置 `/utf-8` 编译以确保 Unicode 字面量一致。
2. 案例：ASCII/中文/日文/emoji/组合码点双向 round-trip；空视图；内嵌 NUL；非零终止子视图（先建完整字符串后指定长度）；UTF-8 截断/非法字节序列；UTF-16 孤立 surrogate；错误后 `out` 状态；极长输入边界用**逻辑校验或 mock**，不能申请数 GB 内存。
3. 验证源码文件中 `u8"..."`（`char8_t`）与 `String` 的构造明确转换，不引入隐藏字节 reinterpret 作为字符串编码假设。

### T1.5 — 收尾与迁移合同

1. 小范围替换**本阶段**编码工具自用的 `ToChar/ToWChar`，避免新工具依赖旧 wrapper。
2. `cmake --build --preset build-debug`，运行所有 ENC cases；`progress.md` 记录任务与 SHA。
3. 生成 `StringEncoding` 代码注释示例，供 M2 使用；不触及 Asset/Editor 资源 API。

## Validation — explicit case IDs

| ID | 测试输入 / 场景 | 预期 |
|---|---|---|
| ENC-01 | `"Hello"` UTF-8 ↔ wide | Round-trip 相等 |
| ENC-02 | 中文、日文 BMP 字符 | Round-trip 相等 |
| ENC-03 | emoji U+1F600 (UTF-16 surrogate pair) | 4 字节 UTF-8 正确，wide 为一对 code unit |
| ENC-04 | 空 `StringView` / `WStringView` | 返回成功，输出空 |
| ENC-05 | 带内嵌 NUL 的显式长度输入 | NUL 保留，后续内容不丢 |
| ENC-06 | 非零终止的子视图 | 恰好转换 view 的长度 |
| ENC-07 | 非法 UTF-8（截断、overlong、孤立 continuation） | 失败，不产生部分输出 |
| ENC-08 | 非法 UTF-16（孤立 surrogate） | 失败，不产生部分输出 |
| ENC-09 | 不超过 INT_MAX 的边界检查 / 错误状态 | 不截断 size_t，不隐藏错误 |
| ENC-10 | 旧 `ToChar/ToWChar` 兼容 + Debug build | ABI/源码旧调用通过、正确性不退化 |

## Acceptance Criteria

- [ ] ENC-01..10 通过且有命令/退出码/数据。
- [ ] 新编码 API 不依赖 Win32 头文件泄漏到 Core 头；转换成功/失败语义明确。
- [ ] 使用 Unicode 字节序列与 `std::string::size` 含义得到代码注释/测试覆盖。
- [ ] 无 Asset/Path/Log/UI 公共签名破坏；`progress.md` 记录通过后才转 M2。

## Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

在 `progress.md` 记录如何表达错误和旧 wrapper 处理；本阶段禁止顺手进行全局替换。恢复时优先阅读本文件和编码工具实际代码；未通过 ENC case 不进入 M2。
