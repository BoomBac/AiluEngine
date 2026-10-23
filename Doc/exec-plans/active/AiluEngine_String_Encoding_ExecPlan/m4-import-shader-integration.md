# M4 — Importers, DXC Shader Paths & Third-party Boundaries

## Purpose / Scope / Non-goals

把资源/文件路径新契约落实到 Shader 编译、依赖追踪、FBX/glTF/EXR/DDS 等导入器以及 BlenderLiveLink 边界，保留 DXC/Windows 必须的宽字符串 API。不改变 Shader 编译算法、纹理格式和导入器生成逻辑。

## Architecture Constraints / Baseline

- DXC/FXC 的 filename 可为 wide，EntryPoint/Target/宏 token 的窄字符串未必需要改为 wide。
- `D3DShaderCompileDesc::_filename` 是 `std::wstring`，`_entry_point` / `_target` 为 `std::string`；与外部 API 合同一致，不应机械统一。
- `ShaderDependencyPath.h` 返回 `WString` 并做 Windows `towlower`；M3 后要确认 keys/Reload 服务使用相同规范化策略。
- `GltfParser` 使用 JSON UTF-8 URI，当前有 URI→WString→FileManager 的转换链；第三方库 `char*` 路径是否 UTF-8 需要逐个 API 验证。

## Target Outcome

Shader 包含文件与导入器可以在 Unicode 磁盘目录中正确解析；逻辑 URI、native path、shader identifier 三者不会被混淆；DX12 debug names / Win32 调用仍合法；hot reload 可命中相同文件。

## Relevant Files

`Engine/Inc/RHI/DX12/D3DShaderCompiler.h`; `Engine/Src/RHI/DX12/{D3DShaderCompiler.cpp,D3DShader.cpp}`; `Engine/Inc/Render/ShaderDependencyPath.h`; `Engine/Src/Render/Shader.cpp`; `Engine/Src/Framework/Parser/{GltfParser.cpp,FbxParser.cpp,HDRParser.cpp,DDSParser.cpp,PngParser.cpp}`; `Engine/Src/Assets/{AssetHandlers.cpp,TextureImporter.cpp}`; `Engine/Src/Framework/Common/FileWatcher.cpp`; `Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp`。

## Implementation Tasks

### T4.1 — Shader 输入与 DXC/FXC 边界

1. 根据当前调用图区分 `D3DShaderCompileDesc::_filename`（native path）与 `_entry_point`/`_target`（DXC tokens）；只把 filename 的**内部来源**收敛为 `Path`，在 `DxcCreateInstance`/LoadFile/FXC API 边界显式 `.c_str()` of native wide，并保留旧宽文件名 wrapper。
2. 保留 `D3D_SHADER_MACRO` 的 `const char*` 生命期与编译目标字符集；不能先改 macro/name 为 UTF-16 再传到要求 char* 的接口。
3. include path、include callbacks、编译器返回依赖名需转成与 M3 相同 canonical `Path` 或可比较 UTF-8 key；路径 normalize 发生在统一入口而非到处 `ToWChar`。
4. 需要确认 DLL/外部 SDK 对 `std::wstring` 路径长度、路径扩展前缀 `\\?\` 的支持；编译器编译失败应携带可显示的 UTF-8 错误路径。

### T4.2 — Shader dependency hot reload

1. 跟踪 `NormalizeShaderDependencyPath` / `NormalizeShaderDependencyPaths`、`ParseIncludeDependencies`、`ResourceReloadService::ReloadShaderDependencies` 的集合 key 及比较策略。
2. 若 M3 改成 UTF-8 key，不得将 `towlower` 简化为对 UTF-8 字节 `std::tolower`；Windows 大小写处理先遵循旧行为和 M2 path comparer 约定。
3. 测试 root shader 在中文目录、include 在中文同/子目录，以及一次改动触发且仅触发关联 Shader 的重编译；源文件变化后 snapshot watch key 没有漏命中。
4. Shader cache key/依赖 hash 前后对比；若发生编码 representation 变化，必须清晰解释如何避免错误命中或不必要全量失效。

### T4.3 — glTF / 资源 URI / 依赖的分层处理

1. 对 glTF `.gltf` 外部 buffer/image `uri` 严格按 JSON 字符串 UTF-8 解析；保留 `%xx`/URI escaping 的**现有**语义，不在本轮无证据改变 decode 或 sanitize 规则。
2. `utf8 URI → validated logical relative path → native parent_path / resolved path`，不直接 `fs::path(uri)`；禁止 `../` 突破 import 允许根目录（以当前导入规范确认），不能静默 fallback 到 CWD。
3. FBX material/mesh 名称与 filesystem path 是不同数据。FBX SDK 的 char* 转码必须验证 SDK 实际 API 合同，不能把宽转窄后一律当 UTF-8 文件名。
4. EXR/HDR/TinyEXR、stb、DDS/PNG 若第三方 reader 只支持 char* filename：调查 UTF-8 是否支持；不支持时优先使用已有 memory-buffer decode / 原生文件流，避免用 ACP 而损坏中文路径。
5. 保证导入器输出 Runtime Object Name 为 UTF-8，源路径保持 Path；不改变 Texture/Material Artifact bytes 和 importer version，除非现有版本策略要求。

### T4.4 — Plugins / Blender Live Link / Script IO

1. `Plugins/BlenderLiveLink` 中 AssetPath helper 返回 `wstring`，先判定它生产的究竟是逻辑 URI 还是原生路径，逻辑 URI 改为 UTF-8；保持外部 LiveLink JSON/message 协议字节不变。
2. ScriptSystem 的文件名与源码内容分离；`String` source 保留 UTF-8/原始文件字节，`Path` 用于读写。
3. 对插件动态库/组件 URI、DLL 绝对路径按系统 Path 转换，在 `LoadLibraryW` 等 Win32 边界使用 UTF-16；插件 session reconnect 后 asset identity 不变。

### T4.5 — Win32/DX12 debug 边界审计

1. `D3DResource::SetName`、GpuResource debug label、`SetThreadDescription` 等保留 wide API；如上层已经 `String`，在最终 backend 入口转换一次并确保临时对象有效期覆盖 API 调用。
2. `D3D_SHADER_MACRO`, Blob pointer, Dxc string encoding, ID3D12 object name 分别按 SDK 合同处理；不要泛化为“DX12 都应该 WString”。
3. 如某些 Win32 A 版本仍在自有代码，检查是否真正需要迁到 W 版本；不能未经验证更改 DLL 调用 ABI。

### T4.6 — 阶段验收

1. 新增/复用 `Shader` / `AssetImportQueueSmoke` fixture，覆盖 Unicode 源文件目录、include、glTF 外部纹理依赖、EXR 等目标测试；环境没装对应 SDK 时标记 `BLOCKED` 而不是跳过写 PASS。
2. 运行 M1/M2/M3 的关键回归子集、本阶段 IMP cases、`cmake --build --preset build-debug`。
3. 检查 Debug 输出和依赖 keys；将无法彻底收敛的第三方 char* 路径能力以例外列表留在 `progress.md`。

## Validation — explicit case IDs

| ID | 场景 | 预期 |
|---|---|---|
| IMP-01 | Shader 文件名含中文/日文 | DXC/FXC 编译成功或可诊断硬件/SDK 限制 |
| IMP-02 | Unicode include path / nested include | include 全部命中、无 ANSI 损坏 |
| IMP-03 | Shader dependency rebuild / hot reload | 修改后恰当 invalidation，不漏编译 |
| IMP-04 | Shader cache key before/after | 一致或有明确迁移/重建策略 |
| IMP-05 | glTF external buffer/image 中文路径 | 成功解析依赖及导入，资源 URI 不被破坏 |
| IMP-06 | glTF 非法 `..` 越根 | 被拒绝并报告，不访问越权路径 |
| IMP-07 | FBX mesh/material 中文名称 | 导入对象名称 UTF-8 正确，未改变对象 identity |
| IMP-08 | EXR/HDR/PNG/DDS 中文系统路径 | 经 reader API 可成功加载或明确可复现限制 |
| IMP-09 | BlenderLiveLink / Script / Win32 debug | 协议与行为不变、转码边界明确 |
| IMP-10 | Debug 编译与 M3 回归 | 无资源/Shader 回归，测试记录完整 |

## Acceptance Criteria

- [ ] IMP-01..10 的可运行场景有证据；外部 SDK 不支持的场景列 BLOCKED/明确 Non-goal。
- [ ] 合法 `WString` 使用限于已记录的 native API/SDK 及过渡签名；没有扩大无意义往返转码。
- [ ] shader/glTF 依赖 key 与 ResourceMgr/Watcher 路径策略一致；绝不 silent reload miss。
- [ ] `progress.md` 更新并通过该阶段验收，才能开始 M5。

## Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

对第三方编码假设记录官方/源码依据和实测；未知时保留边界隔离而不是猜测。恢复时只读本文件、直接调用方与编译器/导入器代码；当前 IMP case 未通过则不得进入 M5。
