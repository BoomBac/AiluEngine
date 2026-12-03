# AiluEngine Codebase Hygiene Audit

> **审查范围**：全仓库非第三方、非生成代码（`Engine/`, `Editor/`, `AiluMath/`, `Player/`, `AiluHeadTool/`, `Plugins/`，并结合 `Test/`, `Tools/`, `CMakeLists.txt`, `Doc/architecture/` 进行调用关系与边界交叉验证）。  
> **排除项**：`Engine/Ext/`、`*/generated/*`、构建产物目录。  
> **审查模式**：纯静态与交叉引用审查，未修改任何源码文件。

---

## 1. Executive Summary

### 1.1 代码库基线规模

截至审查基线（排除 `Engine/Ext` 与 `*/generated/*`）：

- **全仓库 C/C++ 代码**：**1,466 个文件，约 401,859 LOC**（其中 `Test/` 274 文件约 90.7k LOC，生产代码约 **311k LOC**）。
- **核心体量分布**：`Engine/Render`（60.2k）+ `Engine/RHI`（28.9k）≈ 89.1k LOC；`Editor/*` 合计约 **103k LOC**（`Widgets` 29.7k、`Automation` 23.4k、`Editors` 14.7k、`Inspector` 7.4k、`Dock` 6.4k、`Common` 5.0k）；`Engine/Framework` 34.9k；`Engine/UI` 22.8k；`Engine/Assets` 9.0k；`Engine/Scene` 7.4k。

### 1.2 代码膨胀与维护复杂度的四大根源

1. **过渡期遗留与未收尾的重构残留**：多次架构演进（RHI 类型重构、Native UI 替代 ImGui/ImGuizmo/ImNodes、反射驱动 JsonArchive 替代 TextArchive/JSONParser、AiluAgentPlugin 替代内置 AIAssistant、D3DPipelineDesc 替代 D3DConvertUtils）留下了大量**零调用或仅剩单一测试调用**的旧实现、全注释文件与空壳 TU，且因 `Engine/CMakeLists.txt` 与 `Editor/CMakeLists.txt` 采用 `GLOB_RECURSE`，这些死代码至今仍在参与编译。
2. **生产目标与测试/验收代码边界失守**：`Editor.exe` 在 **Debug 与 Release** 中均无条件编译并链接了约 **7,300+ LOC** 的测试/验收驱动（`AutomationBatchRunner.cpp` 4,203 LOC、`E2EGameAcceptance.cpp` 1,873 LOC、`LauncherHandoffSmoke.cpp` 1,241 LOC），且生产文件 `EditorMain.cpp` 与 `AutomationBatchRunner.cpp` 直接通过相对路径 `../../Test/*.h` 引用 `Test/` 头文件，甚至在 `AutomationBatchRunner.cpp` 中重新编译了第二份 `STB_IMAGE_IMPLEMENTATION`。
3. **缺少薄而可信的基础 Helper 导致的横向复制粘贴**：FNV-1a 64-bit 哈希在全仓独立复制 **20+ 处**；ASCII 小写转换复制 **17+ 处**；资产编辑器的属性行/暗色样式/3D 预览相机操控在 5–8 个编辑器中成块复制（并导致 115+ 处硬编码暗色破坏 B1 Light 主题）；`Automation` 各服务间重复手写 JSON 提取、向量转换与 O(N) `ResourceMgr` 线性扫描；DX12 侧重复三份几乎相同的 Bindless Root Signature 构建逻辑。
4. **审查中暴露的真实隐藏缺陷与无效资源加载（Latent Hygiene Bugs）**：工具层与残留兼容代码不仅带来体积膨胀，还隐含了多个真实 Bug，例如 `StringUtils::Equal` 的 `case_insensitive` 逻辑取反（38 处调用）、`JsonArchive.cpp:248` 与 `TextParser.cpp:134` 将 `sizeof(buffer)`（8 字节指针大小而非 65536）传给 `rapidjson::FileReadStream`、`ObjectDetail.h:1` 与 `CommonView.h:1` 头文件宏保护冲突（`__COMMON_VIEW__`）、`VolumetricFog.cpp:414` 停用的 MaxZ 路径仍在加载并持有 ComputeShader、`EditorLayer::OnUpdate` 每帧空跑已注释掉的 IK 求解器、`CopyColorPass` 构造时白白分配未使用的 256B GPU `ConstantBuffer`、`WireFramePass` 绑定未赋值的空 `RTHandle{}`、`CookPipeline`/`AssetHandlers` 给动画制品误打 `kTextureImporterVersion`，以及 4 份手工 JSON 转义实现规则互不一致。

> **文档与仓库事实校准注记**：`AGENTS.md` §8 仍提及 `RenderPipeline` 中的旧 `RenderObject`/`VisibilityObject`/`ViewEntity`/`FramePacket` 路径，但源码与 `Doc/architecture/index.md:182` 已确认其完全移除，本报告不再列为待清理项，建议顺手更新 `AGENTS.md`。

### 1.3 整体判断

AiluEngine 的**宏观架构边界是清晰的**（Engine 零反向依赖 Editor、RenderGraph 与 RHI/Types 的 SDK-free 边界已建立、Engine UI 零 ImGui 依赖、AssetRegistry 与 ResourceMgr 职责已开始拆分、AiluMath 独立目标干净）。当前最突出的问题不是“架构需要推倒重来”，而是**快速迭代后的收尾清理不足**：删除已验证零用途的历史代码、隔离 Editor 中的测试代码、修补工具层 Bug 并收敛高频重复 Helper，即可在**低风险、不破坏现有架构边界**的前提下显著降低维护与构建负担。

### 1.4 已确认决策（Confirmed Decisions）

以下 4 项审查决策已与仓库维护者确认，作为后续清理执行的直接约束：

1. **`StringUtils::Equal` 反转逻辑**：**修正 `Utils.h` 中的反向实现**（改为 `if (!case_insensitive)`，并修复 `std::tolower(static_cast<unsigned char>(c))`），同时**同步调整 `Engine/Src/Render/Shader.cpp` 的全部 38 处调用点**（30 处传 `false` 改为显式忽略大小写 `true`，8 处省略参数位点核对大小写意图）。
2. **ImGui 调试窗口**：`EditorLayer` `"Common"`、`ResourceBrowser` 等现存 ImGui 调试面板**暂时保留**（不列入当前退场删除范围；仅删除 0 调用的 `ShowStyleThemeEditorWindow`、空壳 `InputLayer`、已废弃的 `ImGuizmo`/`ImNodes`，并将 3 个原生 Widget 的剪贴板迁至 `Platform/Clipboard.h`、修复 `ResourceBrowser.cpp:252` 静态纹理缓存泄露）。
3. **`SurfelGIComponent` 15 个 `[Legacy / No Effect]` 字段**：**保留**（磁盘序列化字段与当前 Inspector 暴露均暂保持原状）。
4. **`AudioEventDocument.h` 与 Lua PascalCase 生命周期回退**：
   - **`Engine/Inc/Audio/AudioEventDocument.h`**：有后续资产持久化计划，**必须保留**，不视为死代码。
   - **Lua PascalCase 生命周期回退**（`ScriptSystem.cpp:899-915` 的 `OnCreate`/`OnUpdate` 等）：**确认可移除**，统一为 `snake_case`，并同步清理 `Test/ScriptRegression.cpp` 中的旧 PascalCase 回归用例。

---

## 2. Helper Duplication

> 重复分类口径：**A. 完全重复**｜**B. 语义重复**｜**C. 局部相似**｜**D. 不必要封装**｜**E. 合理独立**。

| 功能 | 实现位置 | 重复情况 | 推荐归属 | 建议 |
|---|---|---|---|---|
| **FNV-1a 64-bit / 32-bit 哈希与文件摘要 (`HashFile`)** | 内存哈希：`Assets/{AssetArtifact:18, AssetHandlers:104}`, `BuildPipeline/{CookPipeline:41, BuildAssetGraph:940, PackageManifest:753, ShaderCook:108}`, `Gameplay/GameplayRunSession.cpp:35`, `Animation/{SkeletonAsset:12, AnimationControllerAsset.h:22, AnimationEvent.h:14}`, `Render/{ShaderArtifact:13, ShaderArtifactCache:29, RayTraceGI:58, VolumetricFog:164, SurfelGI:682, SurfelReferenceFill:54, CpuTraceSceneAdapter:45}`, `RHI/DX12/D3DShader.cpp:237`, `RHI/Types/{Binding,Buffer,BufferView,PipelineDesc,Sampler,Texture,TextureView}.h`（7 份）, `Editor/Automation/{AutomationContentService:43, E2EGameAcceptance:29}`；64 KiB 分块文件摘要：`CookPipeline.cpp:66` 与 `PackageManifest.cpp:748`（同输出 `fnv1a64:...`，但打开失败时是否清零 `size` 契约分叉）、`AssetArtifact.cpp:76`（返回 `u64`） | **A+B**（全仓 33 处 `1099511628211` 常量） | `Engine/Inc/Framework/Common/Hash.hpp`（通用 FNV-1a）；`Engine/Inc/RHI/Types/Hash.h`（无 Framework 依赖）；`BuildPipeline` 内部统一文件摘要 | **直接合并**：统一 `Fnv1a64`/`Fnv1a32` 原语；`CookPipeline` 直接复用 `PackageManifestReader::HashFile` 并统一失败清零 `size` 契约（保持成功摘要字节与旧 cache/manifest 完全兼容）；`AssetArtifact` 复用底层 FNV-1a 流式原语但保留自身 `u64` 返回接口。 |
| **字符串小写化 (`ToLower` / `Lowercase` / `Lower`)** | `Engine/Inc/Framework/Common/Utils.h:236` 已有 `StringUtils::ToLower`，但另有 16+ 处重复：`BuildAssetGraph:76`, `PackageManifest:139`, `PackageVerification:27`, `RuntimeSuite:36`, `ScriptSystem:90`, `AiluHeadTool:1180`, `Editor/Widgets/{ObjectDetail:80, EditorPreferencesWindow:46, OutputWindow:146, RenderGraphCanvasModel:14, ResourceLifetimeModel:12, MemoryInsightsCpu:75, AssetBrowserContent:83}`, `Editor/Graph/{GraphActionMenu:27, GraphCanvas:70}`, `AutomationEditorService:ToLowerAscii`, `ConsoleCommandRegistry:LowercaseAscii` | **A. 完全重复** | `Engine/Inc/Framework/Common/Utils.h`（去 `<Windows.h>` 后） | **直接合并**：先清理 `Utils.h`（移除 `<Windows.h>`、改为 `inline`、统一 `unsigned char` 安全 `tolower`），一次迁移全部 16+ 局部副本（独立工具 `AiluHeadTool` 保留 1 份）。 |
| **字符串 `Trim` / `SplitPath`** | `Utils.h:114` 已有 `Trim`（仅裁剪 4 类空白）；`ScriptDeclarations.cpp:34`, `ScriptSystem.cpp:80`, `AutomationTypes.cpp:12` 使用 `std::isspace`；`SplitPath("a.b.c")` 在 `TextParser.cpp:102` 与 `JsonArchive.cpp:16` 逐字重复 | **B. 语义差异**（`Trim` 空白集不同）；**A**（`SplitPath`） | `StringUtils`；随 `TextParser` 退役后 `SplitPath` 仅留 `JsonArchive.cpp` | **语义对齐后合并**：统一 `StringUtils::Trim` 为 `std::isspace`（或提供 `TrimAsciiWhitespace`），同步修正 `Split` 多字符步长 Bug；直接退役 `TextParser` 消除 `SplitPath` 重复。 |
| **UTF-8 / UTF-16 转换** | 权威实现：`Framework/Core/StringEncoding.h`（`Utf8ToWide`/`WideToUtf8`）；薄包装：`Utils.h:28-62`（`ToWChar`/`ToChar`，静默吞错）；重复直接调用 Win32 API：`Engine/Src/Platform/Clipboard.cpp:11,24,47,51` | **B. 语义重复** + **D. 不必要封装** | `Engine/Inc/Framework/Core/StringEncoding.h` | **合并**：`Clipboard.cpp` 直接调用 `StringEncoding.h`（补齐 `WC_ERR_INVALID_CHARS`）；`ToWChar`/`ToChar` 明确为兼容便捷函数或逐步迁移至显式错误处理接口。 |
| **剪贴板调用绕过 `Platform/Clipboard.h`** | `Editor/Src/Inspector/ComponentEditors/PersistentIdComponentEditor.cpp:6,33`、`Editor/Src/Widgets/OutputWindow.cpp:25,185`、`Editor/Src/Widgets/WorldOutline.cpp:24,768` 为调用 `ImGui::SetClipboardText` 专门 `#include imgui.h`，而 Engine 已有 `Platform/Clipboard.h` | **B. 语义重复** | `Engine/Inc/Platform/Clipboard.h` | **合并**：三处全部改为 `Clipboard::SetText`，立刻消除 3 个原生 UI 文件对 `imgui.h` 的唯一依赖。 |
| **路径规范化与安全相对路径检查** | `Path.h/.cpp`（`NormalizeDirectoryPath`/`NormalizeLogicalAssetUri`）、`ResourceMgr.cpp:264-280`、`AssetBrowserContent.cpp:139`、`FileWatcher.h:41,88`、`BuildPipeline/{PackageManifest:149, PackageVerification:34, BuildAssetGraph:201}`；`IsWithin` 重复于 `BuildPipeline.cpp:73`, `PackageManifest.cpp:153`, `PackageVerification.cpp:45`, `PlayerRunProbe.cpp:95` | **B. 语义重复** | `Engine/Inc/Framework/Common/Path.h` + `BuildPipeline` 内部共享头 | **部分合并**：逻辑资产路径规范化统一收口到 `PathUtils`；`IsWithin`/`IsSafeRelativePath` 抽到 `BuildPipeline` 私有共享头（不塞进 `Framework` 公共库）。 |
| **二进制 Artifact 读写 Helper (`ReadValue`/`AppendValue`/`ReadString`)** | `Engine/Src/Assets/{AssetArtifact.cpp:30-37, MeshArtifact.cpp:15-22,104, TextureArtifact.cpp:14-21, AnimationClipArtifact.cpp:22-47}` | **A. 完全重复** | `Engine/Inc/Assets/AssetArtifact.h`（或 `Engine/Src/Assets/` 私有头） | **合并**：4 个 Artifact 实现抽取轻量 `BinaryBlobReader/Writer` 私有工具，保留在 `Assets` 模块内部。 |
| **原子写文本 / 读取文件 Helper** | `AssetPersistence.h:SaveAssetTextAtomically` 已存在，但 `AutomationBatchReport.cpp:56`, `ProjectBrowser.cpp:100`, `CookPipeline.cpp:234` 各自手写 `.tmp`+rename；6 处各自手写 `ReadTextFile`/`ReadFileBytes` | **B. 语义重复** | `Engine/Inc/Assets/AssetPersistence.h` / `FileManager` | **合并**：原子写收口到统一原子写接口；测试/独立 CLI 读文件保持局部简洁即可。 |
| **AssetDocument 加载、外部路径构造与 Mesh 文档装配** | `ResourceMgr.cpp:174-191,257-262` 与 `AssetHandlers.cpp:281-314,354-359` 均定义 `LoadAssetDocument<T>` 与 `MakeStoredExternalAssetPath`（且 `ResourceMgr.cpp` 副本缺少 `try/catch`）；`AssetHandlers.cpp:1738` `MeshAssetHandler::Save` 与 `:1811` `SkeletonMeshAssetHandler::Save` 重复装配 header/source/import setting/骨骼依赖/材质引用 | **A. 完全重复（且已漂移）** | `Engine/Src/Assets/` 内部共享头与 `AssetHandlers.cpp` 内部 | **直接合并**：消除 `ResourceMgr`/`AssetHandlers` 双份实现；抽离 `PopulateMeshAssetDocument(...)` 供两类 Mesh `Save` 复用，保留各自 I/O（`.almesh` sidecar 与外部源路径）。 |
| **JSON 手工转义与编解码、Automation 参数提取** | 4 份手工 JSON 转义规则互不一致：`CookPipeline.cpp:671`（仅 `"`/`\`）、`ImageCaptureService.cpp:73`（增换行）、`AutomationSession.cpp:14`（增换行，却已包含 `AutomationJson.h`）、`AutomationJson.cpp:62`（增 `\b`/`\f` 仍缺全部 `U+0000–U+001F`）；另 6 个 Automation 服务重复手写 `arg_string`/`ReadStringMember`/`ToAutomationVector3` | **B. 语义重复（转义规则分叉）** | 引擎侧直接用 RapidJSON Writer；Editor 侧收敛到 `AutomationJson`（补齐 C0 控制字符）+ `AutomationTypes.h` 参数读取器 | **激进收敛**：直接删除 `CookPipeline`、`ImageCaptureService`、`AutomationSession` 3 份手工转义函数，改用 RapidJSON Writer 与 `AutomationJson`（并补全 `U+0000–U+001F` 转义）；统一复用 `AutomationReadModel` 向量转换与 `AutomationTypes.h` 读取器。 |
| **纯恒等/单行转发包装 (`FileWatcher` / `AssetBrowserOperations` / `RHI/Types` / `CMake`)** | `FileWatcher.cpp:159,389` `NormalizePath` 纯转发 `PathUtils::FormatFilePath`（10 调用）；`AssetBrowserOperations.cpp:39,221` `TrimNameCopyInternal`/`TrimNameCopy` 多余双层转发；`RHI/Types/Buffer.h:33` & `Texture.h:56` `Normalize*Desc` 为 `return desc;` 纯恒等函数（19 调用）；4 份 `CMakeLists.txt` 的 `add_source_files_recursive` 在 `GLOB_RECURSE` 后包含死目录递归分支 | **D. 不必要封装** | 直接调用底层入口 / 原位置内联 | **直接删除转发层**：去掉 `FileWatcher` 包装、合并 `TrimNameCopy`、直接删除 `RHI/Types` 的恒等 `NormalizeBufferDesc`/`NormalizeTextureDesc`、将 4 份 CMake 收集器替换为简洁直接的 `file(GLOB_RECURSE ...)`。 |
| **Bindless Root Signature 构建** | `Engine/Src/RHI/DX12/D3DShaderReflectionUtils.cpp:484-546`、`D3DShader.cpp:714-787`（Graphics）、`D3DShader.cpp:1907-1987`（Compute） | **A. 完全重复** | `Engine/Src/RHI/DX12/D3DShaderReflectionUtils.cpp` | **合并**：统一 5 张 Bindless 表与 SRV/UAV 签名拼接逻辑，避免新增 Bindless 槽位时漏改其一。 |
| **DX12 Debug 资源命名 Helper** | `D3DBuffer.cpp:24-35`, `D3DTexture.cpp:23-34`, `UploadBuffer.cpp:23-29`, `D3DGPUTimer.cpp:50-56`（连注释掉的 `//LOG_INFO` 都一致） | **A. 完全重复** | `Engine/Inc/RHI/DX12/dxhelper.h`（精简后的 DX12 私有 helper） | **合并**：收敛为一个 `SetDebugResourceName` Helper。 |
| **`LoadAdditionalShaderReflection` (36 LOC)** | `Engine/Src/RHI/DX12/D3DShader.cpp:1170-1205` 与 `1644-1680`（同一文件内逐字复制两次，均含死循环） | **A. 完全重复** | `D3DShader.cpp` 文件内匿名命名空间 | **合并并删除死循环**：提炼为单份文件内静态函数。 |
| **Editor 属性行 / 节标题 / 暗色样式 Helper** | `Inspector/ComponentEditorHelpers.h`（支持 B1 Light/Dark，默认标签列宽 120） vs `Common/AssetEditorLayout.h`（默认标签列宽 78，但硬编码暗色破坏 Light 主题） vs `Common/EditorPopup.h:38` vs 5 个资产编辑器私有 `AddSectionTitle`/`AddPropertyRow` vs 8 个资产编辑器复制 `StyleText`/`AddInfoRow`/`kPanelColor` | **B. 语义重复（含合法列宽差异，但破坏 Light 主题）** | `Editor/Inc/Inspector/ComponentEditorHelpers.h`（扩展可配置 `label_width` 参数） | **合并并保留列宽参数**：以支持 B1 Light/Dark 的主题感知表单 Helper 统一所有编辑器（通过可选 `label_width` 保留 78/120 布局差异），删除硬编码暗色的 `AssetEditorLayout.{h,cpp}` 与空转发头 `EditorUIHelpers.h`。 |
| **3D 资产预览相机操控 (`Orbit/Pan/Zoom`)** | 6 个资产编辑器逐块复制 ~35 LOC：`AnimationClipEditor:611`, `BlendSpaceAssetEditor:479`, `MaterialAssetEditor:162`, `MeshAssetEditor:72`, `SkeletonAssetEditor:255`, `SkeletonMeshAssetEditor:182`；`GetMeshBounds`/`IsDrawableMesh` 复制于 3 处 | **A. 完全重复** | `Editor/Inc/Animation/AssetPreviewViewport3D.h`（或 `Editor/Common`） | **合并**：在 `AssetPreviewViewport3D` 提供 `BindViewportImageInput(UI::Image*)` 与统一边界计算 Helper。 |
| **颜色按钮更新与 `ColorPicker` 弹窗** | `UpdateColorButton` 复制 3 处（`MaterialAssetEditor:68`, `LightComponentEditor:19`, `StaticMeshComponentEditor:55`）；8 处手写 `MakeRef<UI::ColorPicker>` + `ShowPopupAt` | **A. 完全重复** | `Editor/Inc/Inspector/ComponentEditorHelpers.h` | **合并**：新增一个主题感知的 `AddColorPickerRow` Helper。 |
| **UI `ColorBrush` / `MakeColorBrush` 构造** | `Engine/Src/UI/{Basic:37, ColorPicker:37, Container:40, Style/UITheme:11, TreeView:127}`, `Editor/Src/{Dock/DockManager:35, Graph/GraphCanvas:30, Timeline/TimelineView:31}` | **D. 不必要封装** | `Engine/Inc/UI/Style/UIStyles.h`（`UIBrush::Solid(Color)` 工厂） | **内联/收敛**：给 `UIBrush` 提供静态构造 `UIBrush::Solid(color)`，移除 8 处文件内 Helper。 |
| **`NonCopyable` 双基类** | `Framework/Common/NonCopyable.h:5`（`Ailu::NonCopyable`，非虚保护析构，100 处引用） vs `Framework/Common/Misc.h:8`（拼写错误 `Ailu::Core::NonCopyble`，带虚析构，仅 1 处引用 `Render/Buffer.h:330` `ConstBufferPool`） | **A. 近似重复（析构虚性不同）** | `Engine/Inc/Framework/Common/NonCopyable.h` | **直接合并删除**：`ConstBufferPool` 为全静态接口池，去掉无用 vptr 改为继承 `Ailu::NonCopyable`（无外部 ABI 依赖），直接删除 `Misc.h`。 |
| **`ResourceMgr` GUID 线性查找 (`FindAssetByGuid`)** | `AutomationAssetService:33`, `AutomationContentService:200`, `AutomationDestructiveCommands:22`, `AutomationCommand:54` 均对 `ResourceMgr` 执行 O(N) 遍历 | **A. 完全重复** | `Engine/Inc/Framework/Common/ResourceMgr.h` | **下沉到正确归属**：`ResourceMgr::_asset_db` 本身就是 `std::map<Guid, Scope<Asset>>`，暴露 `GetAsset(const Guid&)`（O(log N)）即可消除 4 处 O(N) 重复扫描。 |
| **Automation 重复命令封装与同文件重复查询** | `AutomationDestructiveService.cpp:15-26` 与 `AutomationWriteService.cpp:18-29` 逐字符相同（`CommandResultToAutomation`/`ExecuteManaged`）；`AutomationCaptureService.cpp` 已有 `FindSurfelGIFeature()`（:80）却在同文件 898/1028/1072 行内联重复 3 次 | **A. 完全重复** | `AutomationCommand.h` / `AutomationCaptureService.cpp` 内部 | **合并**：前者收口至 `AutomationCommand.h`，后者直接调用文件内 `FindSurfelGIFeature()`。 |
| **线程安全队列 (`ConcurrentQueue` / `TryPop`)** | `Framework/Common/Container.hpp`、`Editor/Inc/Automation/ConcurrentQueue.h`、`Plugins/BlenderLiveLink/Inc/LiveLinkCommandQueue.h` | **C. 局部相似 / E. 合理独立** | 各自保留（`LiveLinkCommandQueue` 带协议限流与字节统计；`Automation` 需轻量无 Engine 重依赖） | **不强行合并**：仅确认 `Automation/ConcurrentQueue.h` 是否可直接复用 `Container.hpp` 的 `ThreadSafeQueue`，`LiveLinkCommandQueue` 应保持独立。 |
| **`Algorithm::Permutations` 与 `StringUtils::IsNumeric`** | `Engine/Inc/Framework/Common/Utils.h:336-369`（仅 `Shader.cpp` 2 处调用）；`Utils.h:326`（仅 `UI/Basic.cpp` 3 处调用） | **模块归属错位** | `Shader.cpp` 私有 / `UI/Basic.cpp` 私有 | **迁回所属模块**：不应滞留在全局 `Framework/Common/Utils.h`。 |
| **单调 `IsFinite` 校验** | `SurfelPlacement.cpp:21`, `LightTransport/{CpuTraceScene:17, CpuTraceSceneAdapter:39, CpuTransportSceneAccess:35, IrradianceIntegrator:12}` 等 8 处 | **C. 局部相似 / E. 合理独立** | `Engine/Inc/Framework/Math/MathCommon.hpp` 或保留在 `LightTransport` 内部头 | **轻度收敛**：在 `LightTransport` 内部头提取 1 份 `IsFinite(Vector3f)` 即可，无需为了 3 行检查强耦合 `SurfelPlacement` 与 `LightTransport`。 |

---

## 3. Compatibility Inventory

> 分类口径：**必须保留**｜**建议合并**｜**建议删除**｜**待确认**。

| 功能/接口 | 位置 | 当前用途 | 是否仍然必要 | 建议 |
|---|---|---|---|---|
| **旧版资产文档 Schema 迁移**（Scene V1→V4、`_has_*_component`、Light/Physics3D schema `0→1`、Mesh `_material_identity_version`/`_legacy_slots`、`ScriptPropertyData::_is_override`、`UISlot` `_use_anchor_layout`/`_use_border_alignment`） | `Engine/Inc/Assets/AssetDocument.h`、`Engine/Src/Assets/AssetHandlers.cpp`、`Engine/Inc/UI/UISlot.h`、`Engine/Src/Scene/Component.h` | 保障历史磁盘场景/模型/Widget 资产反序列化兼容，有专门 smoke 测试（`AssetMigrationSmoke`, `Physics3DSerializationSmoke`）与架构文档背书 | **必须保留**（有外部磁盘资产依赖） | **必须保留**；如需淘汰需先提供一次性资产离线迁移工具与明确的版本弃用窗口。 |
| **BlenderLiveLink 协议 v1 兼容**（`fov_degrees` 回退、可选材质字段默认值、能力协商） | `Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp:742-766,1194-1203`、`LiveLinkServer.cpp:280` | 兼容外部 Blender 插件进程间协议 v1 | **必须保留**（跨进程外部插件契约） | **必须保留**。 |
| **`LegacyTexture.h` / `LegacyBuffer.h` / `LegacyFormat.h` / `LegacySampler.h`**（除 `GetFormatChannel`） | `Engine/Inc/Render/Legacy*.h`、`Engine/Src/Render/LegacyFormat.cpp` | RHI `RHI/Types/*` 与上层 `Render/*`、`RenderGraph`、`Material` 之间的过渡转换桥（仍有 17+ 生产调用点） | **阶段性必须保留**（直至上层迁移完成） | **保留桥接层，但删除生产零调用的 `GetFormatChannel`**（`AlgFormat.h:118`, `LegacyFormat.cpp:5`，仅 `RhiLegacyFormatSmoke.cpp` 测试）。 |
| **`ResourceMgr::MigrateLegacyAssetDocuments`** | `Engine/Inc/Framework/Common/ResourceMgr.h:245`、`ResourceMgr.cpp:1541-1544`、`EditorApp.cpp:1782` | **函数体完全为空**的过渡占位 | 否（空壳） | **建议删除**：同步移除 `EditorApp.cpp:1782` 唯一调用。 |
| **`D3DConvertUtils` 旧 PSO 转换函数（11/13 个函数）** | `Engine/Inc/RHI/DX12/D3DShader.h:98-336`、`Test/D3DDepthStencilSmoke.cpp` | 已被 `Engine/Src/RHI/DX12/D3DPipelineDesc.cpp` 取代；8 个零调用，3 个仅被 `D3DDepthStencilSmoke.cpp` 调用且 `kNever` 逻辑已与生产代码分叉 | 否（已废弃内部重复实现，且有 off-by-one 越界隐患） | **建议删除**：将 `D3DDepthStencilSmoke.cpp` 迁移至测试生产 `D3DPipelineDesc.cpp`，删除 `D3DShader.h:98-336`。 |
| **`ComputeShader::Bind(cmd, kernel)` 旧 2 参重载** | `Engine/Inc/Render/Shader.h:482`、`D3DShader.h:456`、`D3DShader.cpp:1402-1540`（140 LOC） | Snapshot 架构前的旧绑定路径 | 否（全仓 **0 调用者**，所有生产与测试均已切 3 参 snapshot 重载） | **建议删除**。 |
| **`Scene::Attach` / 单参 `Scene::Detach`** | `Engine/Inc/Scene/Scene.h:98-100` | 标注 `// --- Compatibility wrappers ---` 的层级 API 包装 | 否（全仓 **0 调用者**） | **建议删除**。 |
| **`TextOArchive` / `TextIArchive` / `IndentBlock` & `INIParser`** | `Engine/Inc/Objects/Serialize.h:16-108`、`Engine/Inc/Framework/Parser/TextParser.h:24-36` | JsonArchive 之前的旧文本序列化与 INI 解析器 | 否（全仓 **0 实例化**；`Camera`/`Skeleton`/`Transform` 的 `operator<<` 需确认是否仍被外部工具依赖） | **建议删除** `TextOArchive`/`TextIArchive`/`IndentBlock`/`INIParser`；`Camera` 文本操作符标注 **待确认**（`scene-ecs.md:222` 有提及）。 |
| **`ImGuizmo` 与 `ImNodes` 残留接入** | `Engine/CMakeLists.txt:152,164,193,197`、`ImGUILayer.cpp:9,11,49,114,152`、`EditorLayer.cpp:13-14,1777-1781` | 已被原生 `TransformGizmo` 与 `GraphCanvas` 完全替代 | 否（全仓 **0 Gizmo / 0 Node 调用**，但仍在编译第三方源码并初始化上下文） | **建议删除**编译集成与上下文代码。 |
| **ImGui 调试窗口（`EditorLayer` `"Common"`、`ResourceBrowser`）与 `StyleThemeEditor`** | `EditorLayer.cpp`（306 处 `ImGui::`）、`ResourceBrowser.cpp`（564 LOC）、`StyleThemeEditor.cpp`（370 LOC 死代码） | 原生 UI 迁移后的旧调试面板；`ShowStyleThemeEditorWindow` 已 **0 调用**；`ResourceBrowser` 仅从 `"Common"` 勾选打开且泄露静态预览缓存 | `StyleThemeEditor` 窗口：否；`ResourceBrowser`/`Common` 调试窗：**已确认暂时保留** | **建议删除** `ShowStyleThemeEditorWindow` 及死绘制函数（仅将 4 个活跃路径/保存函数迁入 `EditorTheme.cpp`）；**保留** `ResourceBrowser` 与其余活跃 ImGui 调试窗（仅修复 `ResourceBrowser.cpp:252` 静态纹理缓存泄露）。 |
| **`render.surfel_spawn_once` 与未声明 `mode` / 无效 `lighting_enabled` 参数** | `Editor/Src/Automation/AutomationCaptureService.cpp:866-882,915-921,1060,1086-1103` | `render.surfel_spawn_once` 无条件返回 `"feature_removed"`；`lighting_enabled` 注释为无效果旧参数 | 否（全仓含 `Test/`、`Tools/`、`.agents/` 均 **0 调用**） | **建议删除**。 |
| **`SurfelGIComponent` 15 个 `[Legacy / No Effect]` Inspector 字段** | `Editor/Src/Inspector/ComponentInspectorFields.cpp:320-336`、`SurfelGIComponentEditor.cpp:654-770` | 暴露已失效的旧算法参数 | **已确认保留**（磁盘反序列化与现有 Inspector 暴露均暂保留） | **必须保留（现阶段）**：维持现状，不做隐藏或删除。 |
| **`memory.status` 方法别名** | `Editor/Src/Automation/AutomationEditorService.cpp:1016-1023` | 与 `memory.stats` 绑定完全相同的 Handler | `Test/` 与 `Tools/` 代码 **0 调用**（仅文档和 `AutomationBatchRunner` 自测提及） | **建议合并**至 `memory.stats`（同步更新 `Tools/MemoryDiagnostics/*.md`）。 |
| **`cpu_render_recording_ms` 字段别名** | `Editor/Src/Automation/AutomationCaptureService.cpp:1250-1252` | 以微秒值同时写入 `_ms` 与 `_us` 字段 | `Test/BenchmarkMeasurementContractTests.py` 与 `RenderCpuBenchmarkReportTests.py` 仍在断言该回退字段 | **待确认 / 建议合并**：先迁移 2 个 Python 测试脚本，再删除易误导单位的 `_ms` 别名。 |
| **Automation 请求 `context.allow_write` / `allow_destructive`** | `Editor/Src/Automation/AutomationJson.cpp:454-455` + 25+ 个 `Test/` 脚本 | 服务端已出于安全加固刻意忽略该字段（由 `TestAutomationTransport.cpp` 验证） | 服务端忽略逻辑：**必须保留**；客户端脚本中 25+ 处发送该字段：**无意义旧载荷** | 保留服务端忽略与单测；分批清理 `Test/` 脚本与 `AutomationDestructiveService.h:11` 过时注释。 |
| **Lua 生命周期 PascalCase 回退 (`OnCreate`/`OnUpdate`)** | `Engine/Src/Framework/Script/ScriptSystem.cpp:899-915` | 兼容旧版 PascalCase Lua 回调，仅 `Test/ScriptRegression.cpp` 显式覆盖 | **否（已确认可移除）** | **建议删除**：移除 PascalCase 回退分支，统一为 `snake_case`，并同步更新 `Test/ScriptRegression.cpp`。 |
| **`Player` `assetMode: "loose_compat"` 与 `EditorMain` `hidden-compat`** | `Player/Src/PlayerApp.cpp:267`、`Editor/Src/EditorMain.cpp:260,758`、`AutomationBatchRunner.cpp:503-551` | 供 `E2eBenchmark.py`、`ProbePlayerBenchmark.py` 与 30 个桌面/离屏测试运行 | 当前仍被活跃测试/基准依赖 | **必须保留（现阶段）**；等基准迁移到 `manifest_v1` / 纯无头渲染后端后再收敛。 |
| **`render.capture_gpu`（旧 GraphicsContext Facade）** | `Editor/Src/Automation/AutomationCaptureService.cpp:302-333` | 被 `Test/RunRhiEditorCapture.ps1` 等 4 个测试脚本调用 | 当前活跃 | **必须保留**，待新 RHI Capture API 替换后合并。 |
| **`Legacy Graphics Tools` 菜单 & `GraphicsAnalyzerLayoutMigration.h`** | `EditorLayer.cpp:2015-2027`、`Editor/Inc/Dock/GraphicsAnalyzerLayoutMigration.h` | 兼容旧 `dock_layout.json` 与自动化引用（`editor-runtime-boundary.md:418`） | 当前仍有 `dock_layout.json:289` 与单测依赖 | **必须保留（现阶段）**。 |
| **双轨纹理加载（`ITextureParser` vs `TextureImporter`）** | `Engine/Src/Framework/Parser/{Png,HDR,DDS}Parser.cpp`、`ResourceMgr.cpp:1840-1925` | `LoadExternalTexture`（11 处调用）仍走 `ITextureParser`，资产导入走 `TextureImporter`；3 参重载（:1887）0 调用 | 双轨属于历史遗留 | **建议合并**到 `TextureImporter` 底层解码通道，并立即删除 0 调用的 3 参 `LoadExternalTexture`。 |
| **`PathUtils` 遗留 `WString` 重载（5 个零调用接口）** | `Engine/Inc/Framework/Common/Path.h:34-68` | UTF-8 迁移后残留的 `IsInAssetFolder`/`RenameFile`/`ExtractExt`/`FormatFilePathInPlace`/`NormalizePathWithoutTrailingSlash(WString)` | 否（全仓 **0 外部调用**） | **建议删除**；顺手修正 `ExtarctDirectory` 拼写。 |
| **依赖类型旧枚举别名 (`kHard`/`kSoft`/`kEditorOnly`)** | `Engine/Inc/Assets/AssetCommon.h:32`、`Engine/Res/Materials/StandardPBR.alasset:9` 及模板资产 | 别名映射到现行分类，内置资产与项目模板仍写 `kSoft` | **阶段性必须保留（直至一次性资产迁移）** | **建议批迁移后删除**：先跑脚本将内置资产与模板的 `kSoft`/`kHard`/`kEditorOnly` 批量迁移为现行枚举名，随后移除别名（若需兼容旧用户项目则保留读取期映射）。 |
| **`ResourceMgr` 两套资源注册 API** | `Engine/Inc/Framework/Common/ResourceMgr.h:281`、`ResourceMgr.cpp:2967,3039`、`Test/NativeSdkConsumer/Main.cpp:120,227` | 新 transient API 管 GUID/ID/Registry 生命周期；旧 pool register 仍服务内部 load/replace/delete 与独立 SDK 样例 | **当前必须保留（并非等价双路径）** | **建议收敛**：明确统一注册/注销所有权后，同步迁移内部 load/replace 与 `NativeSdkConsumer`，淘汰旧 pool 注册入口。 |
| **`Shader` 拼写兼容（`Nevel` & `//info bein`）** | `Engine/Inc/Render/Shader.h:85`、`Shader.cpp:108`、`Tools/AiluShaderTools/src/parser.ts:99` | `Comparison::kNevel = "Nevel"` 为现行运行时拼写；`AiluShaderTools` 仍接受并提示 `//info bein` | 否（历史拼写债，但跨引擎/资产/插件联动） | **建议协同一次迁移删除**：同步更新 `Shader.h/.cpp`（`kNever = "Never"`）、仓库内所有 `.hlsl` 资产与 `Tools/AiluShaderTools`（移除 `//info bein` 兼容别名），避免单边修改导致解析失配。 |
| **Unity Build 残留 CMake 配置** | `CMakeLists.txt:45-46`、`Engine/CMakeLists.txt:227`、`Editor/CMakeLists.txt:40` | 根目录 `option(AILU_ENABLE_UNITY_BUILD)` 已注释，子目标仍消费未显式声明的变量 | 否（配置脱节） | **建议明确收口**：若继续支持 Unity Build 则恢复根目录可见 `option` 与默认值；若不再支持则直接删除 `Engine`/`Editor` 中的 `UNITY_BUILD*` 属性。 |
| **旧 Benchmark Analyzer / Comparator** | `Test/RunBenchmark.py:346`、`SummarizeRhiPipeline.py:202`、`BenchmarkCoreTests.py:13` | Analyzer 仍被 runner 导入；Comparator 仓内仅剩冻结兼容测试与独立 CLI 入口 | Analyzer 阶段性必要；Comparator 可收敛 | **建议合并/退场**：迁移 golden/数据格式后合并 Analyzer；明确 CLI 支持策略后下线旧 Comparator，不因冻结测试无限期保留旧实现。 |
| **`AILU_E2E_FIXTURES` 回退到不存在的 `Test/E2E/space-shooter`** | `Editor/Src/Automation/AutomationBatchRunner.cpp:620-626` | 旧仓库布局兼容回退（目录已不存在） | 否（目录已消失且无 `M6.*` 批测调用） | **建议直接删除**，要求显式传入 `AILU_E2E_FIXTURES`。 |

---

## 4. Abstraction & Encapsulation Issues

### 4.1 生产目标与测试/验收边界倒置（最高优先级结构问题）
- **Release `Editor.exe` 无条件编译链接 7,300+ LOC 测试驱动**：由于 `Editor/CMakeLists.txt:17-37` 递归收集全部 `Editor/Src/*.cpp`，`LauncherHandoffSmoke.cpp`（1,241 LOC，全仓无任何脚本调用，仅 `EditorMain.cpp:481` 在命令行解析层屏蔽 Release，源文件本身无 `#ifdef _DEBUG`）、`AutomationBatchRunner.cpp`（4,203 LOC，且重复定义 `STB_IMAGE_IMPLEMENTATION`）与 `E2EGameAcceptance.cpp`（1,873 LOC）均被打进 Release `Editor.exe`。
- **5 个未加 `#ifdef _DEBUG` 的 Launcher 烟测/故障注入 CLI 开关**：`EditorMain.cpp:493-558` 的 `--launcher-template-create-smoke`、`--launcher-native-input-smoke`、`--launcher-window-smoke`、`--launcher-fail-after-theme`、`--launcher-fail-font-init` 均可在 Release 触发，且全仓无脚本调用；同理 `Plugins/AiluAgentPlugin/Src/AiluAgentPlugin.cpp:60` 的 `AILU_AGENT_PLUGIN_FAIL_ON_LOAD` 环境变量在 Release 生效。
- **生产代码反向 `#include` `Test/` 头文件**：`EditorMain.cpp:5-7` 直接 `#include "../../Test/{E2eFrameCapture,GpuMemoryAllocatorBaselineProbe,Physics3DDeliveryRun}.h"`，`AutomationBatchRunner.cpp:30` 直接 `#include "../../../Test/EditorPickingAcceptance.h"`。应将共享的基准采集/探针契约抽离到独立接口或测试专用可执行目标，禁止生产源码向上/平级反向依赖 `Test/`。

### 4.2 单一实现 / 零多态价值接口与冗余包装层
- **`IRenderPass`**（`Engine/Inc/Render/Features/RenderFeature.h:55-67`）：仅有 `RenderPass` 一个子类，全仓 **0 处多态引用**，且带有无意义的 `const bool` / `const void` 返回修饰。建议直接将接口内联进 `RenderPass`。
- **`IRuntimeModule`**（`Engine/Inc/Framework/Interface/IRuntimeModule.h:8-15`）：全仓 **0 处多态调用**（`TimeMgr` 甚至以 `private` 继承它）。可直接移除基类或明确其实际职责。
- **`ITextParser`**（`Engine/Inc/Framework/Parser/TextParser.h:12-22`）：0 处多态调用，`INIParser` 0 调用，`JSONParser` 仅 1 处调用（`Font.cpp:289`）。建议让 `Font.cpp` 直接用 RapidJSON/JsonArchive 并退役整个 `TextParser`。
- **`TStaticAssetLoader` / `TStaticMeshLoader` / `TStaticTextureLoader`**（`Engine/Inc/Framework/Parser/AssetParser.h:12-68`）：后两者全仓 0 调用（且 `TStaticTextureLoader<kPNG>` 误返回 `FbxParser`！）；`TStaticAssetLoader` 仅用模板包装了一个 3 分支 `if/else` 工厂，改为普通工厂函数更直观。
- **纯 1-to-1 转发子类/类型**：
  - `SpriteAtlasEditor`（`.h` 13 LOC / `.cpp` 1 LOC）：空 `final` 子类，直接注册 `SpriteAssetEditor` 即可。
  - `ColliderComponentEditor` & `RigidBodyComponentEditor`（各 16+9 LOC）：100% 转发给 `MultiComponentEditor`，直接注册 `MultiComponentEditor` 即可。
  - `PopupMenuAction`（`EditorPopup.h:17-25`）：与 `UI::MenuEntry` 6 字段逐字相同，每次右键菜单还要递归转换拷贝，一行 `using PopupMenuAction = UI::MenuEntry;` 即可消除。
  - `BuildVerification::VerifyPackage`（`Editor/Src/BuildPipeline/BuildVerification.cpp:73-76`）：1 行转发 `Build::PackageVerifier::Verify`，`Editor/` 内 0 调用（仅 `PackageVerificationSmoke.cpp` 1 处调用）。
  - `D3DShader::Bind`（`D3DShader.cpp:1284-1287`）：纯转发 `Shader::Bind`。
  - `FlowGraphSchema`（`FlowGraphSchema.cpp`）：`CanConnect`/`CollectNodeActions` 纯转发基类，仅 `AllowsCycles()` 返回 `true`。
  - `ResourceMgr::AssetMountDesc` vs `AssetMountDomain`（`ResourceMgr.h:133-157`）：完全相同的 5 字段重复结构。
  - `UIElementVisualStyle` vs `UIBorderStyle`（`UIStyles.h:47-62`）：完全相同的单字段结构；且 `UIStyles.h` 的手写逐字段 override 结构导致 `UIStyles.gen.cpp` 膨胀至 **7,026 LOC**，`UITheme` 中 3 张样式表从未被查询、10 个 `Set*Style` 零外部调用。
- **过度模板与空转封装**：
  - `DDGI.cpp:119-175`：6 个 `if constexpr (requires { volume._field; })` 模板函数，仅在同文件针对唯一具体类型 `DDGIVolumeComponent` 调用（该类型必然拥有全部 6 个字段）。
  - `AutomationAdapterRegistry::_specialized`（`AutomationAdapter.h:71`）：声明了三层分发，但全仓无 `Register()` 方法，`_specialized` 永久为空，`Find()` 永久返回 `nullptr`。
  - `AutomationReflectionService`（55 LOC）与 `AutomationBuildProfileService`（61 LOC）：分别为 1–2 个极简方法拆出独立类与独立 TU。
  - `CommandBuffer::Impl`（`CommandBuffer.cpp:115-1520`）：~430 LOC 纯 1-to-1 Pimpl 转发且未隔离任何 DX12/平台类型（仅避免头文件包含 `Material.h`/`GfxCommand.h`），属于中长期可简化的封装开销（P2）。
  - `StreamlineDx12Bridge.cpp`（547 LOC）：职责混杂——既承载 DX12 COM 升级桥（4 个静态函数），又承载上层 `Render::StreamlineSR` 与 `Render::SuperResolution` 完整编排，应拆分到 `Engine/Src/Render/StreamlineSR.cpp`。

### 4.3 上帝对象、状态重复与头文件/构建卫生问题
- **上帝文件与重复状态**：
  - `EditorLayer`（3,141 LOC）：混合原生工具栏、6 个 ImGui 调试窗、UI Reflector、ProfileWindow、空跑 IK 求解器与废弃 ImGuizmo 状态；`_selected_entity` 重复缓存 `Selection::FirstEntity()`，`_scene_vp_rect` 只写不读，`_viewport_size` 与 `RenderView`/`EditorConfig` 重复。
  - `EditorApp`（2,913 LOC）：直接在头文件中内嵌 ~65 个 Launcher 控件指针、线程/互斥锁与烟测状态，建议拆出独立 `LauncherController`。
  - `DockManager.cpp`（4,504 LOC）：树算法、拖拽命中、浮动窗口宿主与布局模板全部堆在单文件内。
- **依赖边界与头文件污染**：
  - `Engine/Inc/Framework/Common/ResourceMgr.h:16-24` 处于基础 `Framework/Common`，却直接 `#include` 了 `Render/{Font,Mesh,Shader,Texture,SpriteAtlas}`、`Scene/Scene.h`、`Animation/SkeletonAsset.h`（已知历史债务，应阻止继续扩大）。
  - `Engine/Src/Framework/Parser/DDSParser.cpp:6-7` 跨层包含 `RHI/DX12/D3DContext.h` 与 `dxhelper.h`，仅为了用一行 `ThrowIfFailed`（:74）。
  - **12 个公共头文件在全局作用域污染命名空间**：`ALMath.hpp:18`（`using namespace Ailu::Math;`）、`D3DTexture.h:16`（`using namespace Ailu::Render;`）、`D3DShader.h:16-34`（19 个全局 `using`）及另外 9 个 `RHI/DX12/*.h`（`ComPtr` 等）；`Utils.h:10` 直接 `#include <Windows.h>` 并将所有工具函数声明为 `static`（每个 TU 重复生成一份代码）。
  - **`Editor/Inc/Widgets/StyleThemeEditor.h` 错位**：把活跃的全局主题 API 与已死 ImGui 编辑器窗口绑在同一个头文件中，迫使 12 个非 ImGui 文件包含 `Widgets/StyleThemeEditor.h`。
  - **大小写不一致风险**：磁盘文件名为 `Engine/Inc/RHI/DX12/RayTracing/D3DRaytracingShader.h`，而 `RayTracingShader.cpp:8` 以 `D3DRayTracingShader.h` 包含（仅在大小写不敏感的 Windows 文件系统碰巧通过）。
- **`Engine/CMakeLists.txt` 及多目标 CMake 构建卫生问题**：
  - 4 份 `CMakeLists.txt`（`Engine`/`Editor`/`Player`/`Test`）中的 `add_source_files_recursive` 均包含无意义的 `if(IS_DIRECTORY ...)` 死递归分支；
  - 根目录 `CMakeLists.txt:45-46` 注释了 Unity Build `option`，但 `Engine/CMakeLists.txt:227` 与 `Editor/CMakeLists.txt:40` 仍在读取 `${AILU_ENABLE_UNITY_BUILD}`；
  - `Engine/CMakeLists.txt` 中 `CORE_MODULE`（:115-123）定义后从未被引用；`RENDER_MODULE`、`RHI_DX12`、`UI_MODULE`、`ANIM_MODULE` 已通过 `add_source_files_recursive` 进入 `PROJECT_SOURCES`，却在 :215 被再次拼接到 `SOURCE_LIST`（且混含死文件 `VoxelGI.cpp` 与 `Curve.cpp`）；:185 `set_source_files_properties(IMGUIZMO_SRC ...)` 漏写 `${}`，属性未生效；:215 引用了已注释的未定义变量 `${IMGUI_PLOT}`。

---

## 5. Dead Code & Legacy

> 以下条目均已针对 `ACLASS`/`ASTRUCT`/`AENUM`、`*/generated/*`、`CMakeLists.txt`、`Test/`、`Tools/`、`Player/`、`Plugins/` 及 `*.json` 完成交叉验证。

### 5.1 可整文件直接删除的死文件 / 全注释文件 / 空壳 TU（共 32 个文件，~2,300+ LOC）

| 类别 | 文件路径 | 规模 | 验证证据 |
|---|---|---:|---|
| **100% 注释掉的文件** | `Engine/Inc/RHI/DX12/Exp/{DescriptorAllocation,DescriptorAllocator,DescriptorAllocatorPage,DynamicDescriptorHeap}.{h,cpp}`（8 文件） | ~679 LOC | 全文注释，0 引用，仍被 CMake GLOB 扫描 |
| | `Engine/Inc/Framework/Common/Reflect.h` + `Engine/Src/Framework/Common/Reflect.cpp` | 482 LOC | 全文 `/* ... */`，仅 `Material.h:6` 与 `Texture.h:32` 无意义 include |
| | `Engine/Inc/Render/RenderQueue.h` + `Engine/Src/Render/RenderQueue.cpp` | 85 LOC | 全文注释，仅 3 处无意义 include |
| | `Engine/Inc/Framework/Common/Memory.h` + `.cpp` | 66 LOC | 全文注释，0 引用 |
| | `Engine/Inc/Framework/Common/EntryPoint.h` | 29 LOC | 全文注释，0 引用 |
| | `Engine/Inc/Framework/Common/LogMgr.h` | 20 LOC | 全文注释，0 引用 |
| **零引用废弃头文件/源码** | `Engine/Inc/RHI/DX12/DXRSample.{h,cpp}` | 191 LOC | 0 调用者，仍编译进 `Engine.dll` |
| | `Engine/Inc/Objects/MemberAccessor.h` | 127 LOC | 0 include，未完成草稿 |
| | `Engine/Inc/Framework/Common/GfxConfiguration.h` | 64 LOC | 0 include，0 调用 |
| | `Engine/Inc/Render/Features/VoxelGI.{h,cpp}` | 48 LOC | 无反射宏，0 实例化，`SupportsView` 恒返回 `false`；同时移除 `SceneRenderPreparation.cpp:526` 写入但无人读取的 `_vxgi_data` |
| | `Engine/Inc/Framework/Common/CommandLineApp.h` | 24 LOC | 0 活跃引用，且签名已无法编译 |
| | `Engine/Inc/UI/UIStyle.h` | 20 LOC | 0 include，被 `UI/Style/UIStyles.h` 取代（带 `ASTRUCT` 却缺 `GENERATED_BODY()`） |
| | `Editor/Inc/Widgets/AIAssistantWindow.{h,cpp}` + `Editor/Inc/Automation/AIAssistant.{h,cpp}` | ~615 LOC | 窗口实例化已在 `EditorLayer.cpp:1475` 注释，已被 `AiluAgentPlugin`+`AgentDockWindow` 取代；当前 `EditorApp.cpp:1858` 仍每次启动白初始化（同步清理 `Test/Src/TestAIAssistant.cpp`） |
| | `Editor/Inc/Widgets/CommonView.{h,cpp}` + `CommonView.gen.*` | 97 LOC | 0 运行时调用，0 JSON 布局引用，且包含不安全静态全局与 `#ifndef __COMMON_VIEW__` 宏冲突 |
| | `Editor/Inc/Widgets/InputLayer.{h,cpp}` | 69 LOC | 5 个虚函数全空，却仍在 `EditorApp.cpp:1666` 堆分配并入栈 |
| | `Editor/Inc/Graph/GraphPreviewWindow.{h,cpp}` | 66 LOC | 0 调用，无反射 |
| **空文件 / 无意义 1-9 行桩文件** | `Engine/Inc/Framework/Core/Containers/Set.h`（0 LOC）、`Editor/Inc/Dock/DockStyle.h`（3 LOC，空宏保护）、`Engine/Src/Framework/Math/ALMath.cpp`（1 LOC）、`Engine/Src/Render/2D/SpriteAtlas.cpp`（1 LOC）、`Editor/Src/Common/AssetEditorLayout.cpp`（1 LOC）、`Engine/Src/Animation/Curve.cpp`（3 LOC）、`Engine/Src/Assets/ScriptAsset.cpp`（4 LOC）、`Engine/Src/Objects/ReflectTemplate.cpp`（5 LOC）、`Editor/Src/Common/Undo.cpp`（9 LOC，错误命名空间） | 27 LOC | 纯空 TU，徒增编译单元与 CMake 清单噪声 |

### 5.2 高价值局部死代码与无效成员（按模块）

- **Engine/RHI & Render**：
  - `Engine/Inc/RHI/DX12/dxhelper.h`：11 个微软样例死函数/宏（`SAFE_RELEASE`, `GetAssetsPath`, `ReadDataFromFile`, `ReadDataFromDDSFile`, `SetNameIndexed`, `NAME_D3D12_OBJECT*`, `CalculateConstantBufferByteSize`, `CompileShader`, `ResetComPtrArray`, `ResetUniquePtrArray`）。
  - `Engine/Inc/RHI/DX12/dxrhelper.h`：~135 LOC 死代码（`PrintStateObjectDesc`, `ShaderTable::DebugPrint`, `SizeOfInUint32`）。
  - `D3DShader.h/.cpp`：~240 LOC 死 `D3DConvertUtils`、140 LOC 死 `D3DComputeShader::Bind(cmd, kernel)`、`GetSignature`/`GetRootParameters`/`GetVertexInputLayout`、`D3DVariantElement::_root_parameters`（白占常驻内存）、4 个未读写 `ID3D12ShaderReflection` 指针、不可达 `case kSampler` 分支、2 个死静态函数（`ConvertTopologyToType`, `GetShaderDataType(DXGI_FORMAT)`）。
  - `UploadParamsGPSO`（`GraphicsPipelineStateObject.h:73`）及 `D3DGraphicsPipelineState.cpp:209` 不可达 `dynamic_cast` 分支。
  - `GraphicsContext::TryReleaseUnusedResources`、`GraphicsContext::TakeCapture`（0 调用）；`CommandBuffer::{SetViewports, SetScissorRects, DrawMeshIndirect}`（0 调用）；`Render::TextureHandle`（`Texture.h:592`，0 调用）；`RenderPipeline::RenderEvent`（0 调用）。
  - `Renderer`：4 个未赋值的旧 `RTHandle` 成员（`_camera_color_handle` 等，导致 `WireFramePass` 失效）、死钩子 `RegisterEventBeforeTick`/`AfterTick`/`UnRegister*`（定义已注释）、`ResizeBuffer`/`_resize_events`、只写 `_b_init`。
  - `VolumetricFog`（`VolumetricFog.cpp:88-105,312,330,414,426`、`VolumetricFog.h:142,172`）：MaxZ pass、HLSL 采样与绑定已全部停用注释，但 C++ 初始化仍在加载 `Shaders/hlsl/Compute/max_z.alasset` 并长期持有未消费的 `_max_z_cs` 成员（注：`assetdb.alasset:220` 资产文件是否删除另行核实，先删除 C++ 加载与持有链）。
  - `CommonPasses`：`CopyColorPass` 构造中分配但从不使用的 `_p_obj_cb`（256B GPU CB）及 `_p_blit_mat`/`_p_quad_mesh`/`_half_sceen_rect`；`CopyDepthPass` 3 个未使用成员；`WireFramePass` 2 个未使用成员。
- **Engine/Framework & Assets & Objects & BuildPipeline**：
  - `Engine/Src/Objects/JsonArchive.cpp:261-280,320-516`：~216 LOC 从 `JSONParser::Impl` 复制残留的零调用方法（连第 518 行注释都还写着 `JSONParser 实现`）。
  - `Engine/Inc|Src/Framework/Common/ResourceMgr.*`：~130 LOC 死函数/成员（`SaveAssetDocument`, `FillMaterialGuidList`, `GetLinkedAssetGuidString`, `LoadMaterialRefs`, `RemapSceneEntityId`, `FormatLine`, `ExtractCommonAssetInfo`, `Release(const String&)`, `Release(Object*)`, `AddAssetChangedListener`/`RemoveAssetChangedListener`/`_asset_changed_callbacks`, `s_object_sys_path_map`, 只写 `_is_watching_directory`）。
  - `Engine/Inc/Framework/Common/ThreadPool.h:64,118,128,170,179`：只写不读的 `s_is_inited` 与仅 `clear`/`resize` 无读取的 `Vector<TimeMgr> _timers`（保留 UI 消费的 `_thread_status` 与 `_task_time_records`）。
  - `Engine/Src/BuildPipeline/BuildAssetGraph.cpp:72`（`IsZeroGuid`）与 `CookPipeline.cpp:536`（`DomainName`）：匿名命名空间内 0 引用死函数。
  - `FileManager::{BackToParent, GetCurSysPath, IsFileNewer}`；`Hash.hpp::{HashFunc, CommonRuntimeHasher}`；`Utils.h::{GetIndentation, ParseDouble}`；`MathCommon.hpp::{LoadFloat, NextPowOfTwo, ToAngle, NormalizeAngle}`；`Vector::serialize`/`Quaternion::serialize`；`Scene::GetAllSkinedRenderable`；`Solver.h::{EmptyConstraint, IKConstraint}`；`Delegate.h::DECLARE_DELEGATE_VIEW`。
  - **待确认**：`EngineConfig.h:12-19` 中未读的 `None`/`Default`/`All`（需核对 `EngineConfig.json` 兼容性）。（注：`Engine/Inc/Audio/AudioEventDocument.h` 已确认有后续计划，保留不删，见 §1.4 与 §7。）
- **Editor**：
  - `Editor/Src/Widgets/StyleThemeEditor.cpp:62-252,275-416`：~370 LOC 死代码（`ShowStyleThemeEditorWindow` + 复制自 ImGui 的反射绘制器）。
  - `Editor/Inc/EditorApp.h:106-124`：`ASTRUCT() struct TestObj`（0 调用，浪费 182 LOC 生成反射代码）。
  - `EditorLayer.cpp`：每帧空跑的 `ccd_solver`/`fabrik_solver` 残留（L1830-1859）、6 个死 ImGuizmo 字段与空 `ProcessTransformGizmo()`、空 `Begin()`/`End()`、只写 `_scene_vp_rect`、未调用的 `ShowThreadPoolView`、5 个点击无效的 ImGui 复选框（`ShowAssetTable`, `ShowRT`, `ShowAnimClip`, `ShowThreadPoolView`, `ShowNode`）、硬编码个人路径 `"D:/BaiduNetdisk/module/BrowserEngine/resources/3.wav"`（L3077）。
  - `DockManager.h:254-256`：3 个零引用成员（`_is_any_docked`, `_dock_quad_normal_color`, `_dock_quad_hover_color`）。
  - `EditorStyle.h:94-105`：4 个仅在默认构造赋值、零运行时读取的反射字段（需核对 `EditorStyle*.json` 后决定）。
  - `Automation`：`ETestKind::kOffscreenSceneCapture`（不可达枚举与分支）、`AutomationBatchOptions::{_m6_fixture_path, _m1_plugin_path, _m5_plugin_path}`（零外部写入）、`AutomationMethodDesc::_output_schema`（83 个方法全空）、`AutomationMethodDesc::_run_mode`（从未强制校验）、`render.surfel_spawn_once` / `render.surfel_debug_{load,clear}_fixture` / `render.texture_sampling` / `reflection.get_type_schema`（测试与工具 0 调用）、`ELiveLinkMessageType::kServerStatus`（0 引用）。
- **大块注释代码**：`Track.cpp:8-118,139-186`（159 LOC）、`Type.h:386-417,443-465`（55 LOC）、`RenderSystem.cpp:55-81`、`EditorLayer.cpp:1792-1803,1846-1887`、`D3DContext.cpp` 4 处、`Shader.cpp` 2 处。

### 5.3 审查附带发现的真实缺陷（建议优先于纯清理修复）
1. **`StringUtils::Equal` 逻辑取反**（`Engine/Inc/Framework/Common/Utils.h:79-90`）：`if (case_insensitive) return a == b;` 与参数语义恰好相反；全仓 38 处调用均在 `Shader.cpp`（其中 30 处传 `false` 实际依赖了反转后的忽略大小写语义，8 处省略参数意外变成区分大小写）。**已确认方案**：修正 `Utils.h` 反向逻辑、补齐 `std::tolower(static_cast<unsigned char>(c))` 并同步调整 `Shader.cpp` 全部 38 处调用点（`Shader.h:85` 的 `kNevel = "Nevel"` 须随 P2-2 与 `.hlsl` 及 `Tools/AiluShaderTools` 协同迁移，不单边改动）。
2. **JSON 文件读取缓冲区误用指针大小**（`Engine/Src/Objects/JsonArchive.cpp:248` 与 `Engine/Src/Framework/Parser/TextParser.cpp:134`）：分配 65536 字节却传 `sizeof(buffer)`（8 字节）给 `rapidjson::FileReadStream`，严重拖慢大资产 JSON 解析。
3. **头文件宏保护冲突**（`Editor/Inc/Widgets/ObjectDetail.h:1-2` 与 `CommonView.h:1-2`）：均使用 `__COMMON_VIEW__`；`Misc.h:1-2` 与 `SystemInfo.h:1-2` 也存在 `#ifndef` / `#define` 拼写不匹配导致保护失效。
4. **动画制品误用纹理导入版本号**（`CookPipeline.cpp:622` 与 `AssetHandlers.cpp:2562`）：将 `kTextureImporterVersion` 赋给 `kAnimationPayload` 制品 Key。
5. **BlenderLiveLink 遥测漏统计 3 种消息**（`BlenderLiveLinkPlugin.cpp:209`）：硬编码数组遗漏了 `25u`、`26u`、`32u`。
6. **`ResourceBrowser.cpp:252` 静态纹理缓存泄露**：文件静态 `s_sprite_previews` 持有 `Ref<RenderTexture>` 且永不清理，存在跨项目/关机悬挂 GPU 资源风险。

---

## 6. Recommended Cleanup

### P0 — 存在明显架构边界问题、真实缺陷或发布包污染

#### P0-1：修复审查暴露的隐藏缺陷与宏/头文件污染
- **问题描述**：基础工具与高频头文件中存在逻辑取反、8 字节 JSON 读缓冲、Include Guard 冲突与全局命名空间污染。
- **涉及文件和符号**：
  - `Engine/Inc/Framework/Common/Utils.h:79-90`（`StringUtils::Equal`）、`:146-175`（`StringUtils::Split`）
  - `Engine/Src/Objects/JsonArchive.cpp:248`、`Engine/Src/Framework/Parser/TextParser.cpp:134`
  - `Editor/Inc/Widgets/ObjectDetail.h:1-2`、`Engine/Inc/Framework/Common/SystemInfo.h:1-2`
  - `Engine/Src/BuildPipeline/CookPipeline.cpp:622`、`Engine/Src/Assets/AssetHandlers.cpp:2562`
  - `Engine/Inc/RHI/DX12/D3DTexture.h:16`（`using namespace Ailu::Render;`）、`D3DShader.h:16-34`、`Engine/Inc/Framework/Math/ALMath.hpp:18`
  - `Engine/Inc/RHI/DX12/RayTracing/D3DRaytracingShader.h`（文件名大小写）
- **当前实现的问题**：会导致 JSON 读取性能退化、大小写比较语义混乱、Unity Build 或跨头文件包含时符号静默丢失/冲突、以及非 Windows 或严格路径校验失败。
- **推荐修改方案**：
  1. **（已确认）** 修正 `StringUtils::Equal` 的反向条件为 `if (!case_insensitive)`（并对 `std::tolower` 使用 `static_cast<unsigned char>`），同步调整 `Engine/Src/Render/Shader.cpp` 的全部 38 处调用点（30 处 `false` 改为 `true` 或默认忽略大小写，8 处省略参数统一确认大小写行为；`Shader.h:85` 的 `kNevel` 留至 P2-2 与 `AiluShaderTools` 协同迁移）；修正 `Split` 步长；
  2. 将 `sizeof(buffer)` 改为 `65536u`；
  3. 修正 `ObjectDetail.h` 为 `#pragma once` / `__OBJECT_DETAIL_H__`；
  4. 引入独立 `kAnimationClipImporterVersion`（确认与现有缓存兼容）；
  5. 移除 DX12 头文件与 `ALMath.hpp` 中的全局 `using namespace` / 大量全局 `using`（放到 `.cpp` 或命名空间内部）。
- **影响范围**：`Engine`、`Editor`、`Test` 编译单元、Shader 解析与所有 JSON 资产读取路径。
- **风险**：**中**（`Shader.cpp` 38 处 `su::Equal` 必须与 `Utils.h` 在同一提交中同步调整；移除 `ALMath.hpp` 的 `using namespace` 需补全少数未限定调用）。
- **验收方式**：`cmake --build --preset build-debug` 通过；运行 `Test` 资产序列化、Shader 关键字与 Script 回归测试；对比大场景 JSON 加载耗时。

#### P0-2：解除生产 `Editor.exe` 对 `Test/` 的反向依赖并隔离 Release 中的测试驱动
- **问题描述**：生产 `Editor.exe` 在 Release 下仍编译链接 7,300+ LOC 的烟测/验收代码、5 个未保护的故障注入 CLI 开关与第二份 `STB_IMAGE_IMPLEMENTATION`，且直接 `#include "../../Test/*.h"`。
- **涉及文件和符号**：
  - `Editor/Src/EditorMain.cpp:5-7,479-558`
  - `Editor/Src/Launcher/LauncherHandoffSmoke.{h,cpp}`
  - `Editor/Src/Automation/AutomationBatchRunner.{h,cpp}`（含 `:30`、`STB_IMAGE_IMPLEMENTATION` `:32-34`）
  - `Editor/Src/Automation/E2EGameAcceptance.{h,cpp}`
  - `Editor/CMakeLists.txt:17-37`
  - `Plugins/AiluAgentPlugin/Src/AiluAgentPlugin.cpp:60-61`
- **当前实现的问题**：破坏 `Test -> Editor` 单向依赖、增大 Release 二进制体积与攻击面、导致 `stb_image` 符号在 Engine 与 Editor 双份维护。
- **推荐修改方案（直接一步到位）**：
  1. **直接删除已失去调用方的 `LauncherHandoffSmoke.{h,cpp}`（1,370 LOC）及 5 个 0 脚本调用的 `--launcher-*-smoke` / `--launcher-fail-*` CLI 开关**（同时移除 `EditorApp.h` 中的友元与烟测成员，如需回归请迁移为独立 `Test/` 用例）；
  2. 在 `Editor/CMakeLists.txt` 引入 `AILU_ENABLE_EDITOR_TEST_HARNESSES`（Release 强制 `OFF`），将 `AutomationBatchRunner.cpp` 与 `E2EGameAcceptance.cpp` 移出 Release `Editor.exe`；`AILU_AGENT_PLUGIN_FAIL_ON_LOAD` 仅在 `_DEBUG` 编译；
  3. 彻底消除 4 处 `#include "../../Test/..."`：把 `E2eFrameCapture`/`GpuMemoryAllocatorBaselineProbe`/`Physics3DDeliveryRun`/`EditorPickingAcceptance` 的最小驱动契约下沉为 `Editor/Inc/Automation/` 内部模块或独立测试可执行目标，恢复 `Test -> Editor` 单向依赖；
  4. 删除 `AutomationBatchRunner.cpp` 中的 `STB_IMAGE_IMPLEMENTATION`，改为复用 Engine 图像解码接口。
- **影响范围**：`Editor`、`Test`、`AiluAgentPlugin` 及 CI 批处理命令（`M3ResourceMgrAudit.ps1`, `E2eBenchmark.py`）。
- **风险**：**中**（需保持 `--e2e-capture`、`--batch --run-tests` 在测试构建中的 CLI 契约不变）。
- **验收方式**：`cmake --build --preset build-debug` 通过；验证 `M3ResourceMgrAudit.ps1` 与 `RunE2EGameMcpSmoke.ps1` 仍可运行；确认生产源码中 `rg "\.\./Test/" Editor Engine` 返回 0 结果。

#### P0-3：清理 `D3DShader.h` 废弃 `D3DConvertUtils` 与 `D3DShader.cpp` 死路径、重复 Bindless 签名构建
- **问题描述**：`D3DShader.h` 残留 11 个与 `D3DPipelineDesc.cpp` 重复且已分叉/有越界隐患的转换函数，`D3DShader.cpp` 残留 140 LOC 零调用 `ComputeShader::Bind`，且 3 处复制了完全相同的 Bindless Root Signature 构建代码。
- **涉及文件和符号**：
  - `Engine/Inc/RHI/DX12/D3DShader.h:98-336,368,372-378,388-392,425,456`
  - `Engine/Src/RHI/DX12/D3DShader.cpp:143-171,714-787,1170-1205,1207-1345,1402-1540,1644-1680,1907-1987`
  - `Engine/Src/RHI/DX12/D3DShaderReflectionUtils.cpp:484-546`
  - `Test/D3DDepthStencilSmoke.cpp`
- **当前实现的问题**：RHI 关键热路径维护双套逻辑，Bindless 槽位变更易漏改，单测 `D3DDepthStencilSmoke` 测的甚至不是生产路径，且每个变体永久保存无用的 `_root_parameters`。
- **推荐修改方案**：
  1. 将 `D3DDepthStencilSmoke.cpp` 改为测试生产 `D3DPipelineDesc.cpp`，删除 `D3DShader.h:98-336` 死函数及 `D3DShader.cpp` 140 LOC 2 参 `Bind` 与 0 调用 getter；
  2. 将 3 处 Bindless Root Signature 构建合并到 `D3DShaderReflectionUtils.cpp`；
  3. 合并 2 份 `LoadAdditionalShaderReflection` 并移除死循环；将 `_root_parameters` 改为局部临时变量。
- **影响范围**：`Engine/RHI/DX12` 与 `Test/D3DDepthStencilSmoke.cpp`。
- **风险**：**低-中**（均为内部 DX12 后端，无资产序列化影响，但需做 Shader/PSO GPU 烟测确认根签名字节兼容）。
- **验收方式**：`cmake --build --preset build-debug` 通过；运行 `D3DDepthStencilSmoke`、`ShaderPsoIdentitySmoke`、`RhiBindingIntegrationValidation` 等测试。

---

### P1 — 收益明显、低风险、适合优先执行的瘦身与收敛

#### P1-1：批量删除已验证 100% 死亡的 32 个文件，并彻底简化四份 CMakeLists 与移除 `ImGuizmo`/`ImNodes`
- **问题描述**：全仓仍有 32 个全注释、零引用或 0–9 行空壳文件参与构建或滞留源码树；`Engine/CMakeLists.txt` 重复拼接源码列表并编译已废弃的 `ImGuizmo`/`ImNodes`；四份 `CMakeLists.txt` 的 `add_source_files_recursive` 含死递归分支且 Unity Build 配置脱节。
- **涉及文件和符号**：见 §5.1 完整清单（`Exp/` 8 文件、`Reflect.{h,cpp}`、`RenderQueue.{h,cpp}`、`Memory.{h,cpp}`、`DXRSample.{h,cpp}`、`VoxelGI.{h,cpp}`、`AIAssistant*`、`CommonView.{h,cpp}`、`InputLayer.{h,cpp}`、`GraphPreviewWindow.{h,cpp}`、`UIStyle.h`、`MemberAccessor.h`、`GfxConfiguration.h`、`CommandLineApp.h`、`EntryPoint.h`、`LogMgr.h`、`Set.h`、`DockStyle.h` 等）+ `CMakeLists.txt:45-46` + `{Engine,Editor,Player,Test}/CMakeLists.txt` + `ImGUILayer.cpp`（移除 `ImGuizmo`/`ImNodes`）+ `EditorApp.h:106-124`（`TestObj`）。
- **当前实现的问题**：增加编译单元与代码检索噪声，部分文件（`AIAssistantService`、`InputLayer`、`VoxelGI` 数据拷贝）仍在运行时白耗 CPU/内存，且 CMake 存在重复添加源文件和失效的属性配置。
- **推荐修改方案（直接清理不留过渡壳）**：
  1. 直接删除 §5.1 全部 32 个文件及对应死 `#include`，运行 `AiluHeadTool` 同步清理对应 `.gen.*` 与 `Test/Src/TestAIAssistant.cpp`；
  2. 移除 `ImGuizmo`/`ImNodes` 编译集成与 `ImGUILayer` 上下文代码；
  3. 四份 `CMakeLists.txt` 全部删除 `add_source_files_recursive`，改为显式 `file(GLOB_RECURSE ...)` 分别收集 `Src`/`Inc` 再 `APPEND`；删除 `Engine/CMakeLists.txt` 中未用/重复的 `CORE_MODULE`/`RENDER_MODULE`/`RHI_DX12`/`UI_MODULE`/`ANIM_MODULE`/`IMGUI_PLOT`；根目录明确决定恢复可见 `option(AILU_ENABLE_UNITY_BUILD ...)` 或删除子目标中的 `UNITY_BUILD*` 消费。
- **影响范围**：`Engine`、`Editor`、`Player`、`Test` 构建清单与少量死 `#include`。
- **风险**：**低**（需核对重构后的 CMake `Src+Inc` 文件清单与原有效源列表完全一致）。
- **验收方式**：`cmake --build --preset build-debug` 零未解析符号；对比 CMake 配置后的源清单；启动 Editor 验证布局加载无报错。

#### P1-2：一次性清理热文件死代码、停用资源加载、纯转发层与单实现旧接口
- **问题描述**：引擎核心大文件中堆积了数百行零调用或空跑代码，`VolumetricFog` 停用的 MaxZ 路径仍在加载 shader，且存在多处零多态接口与纯恒等转发层。
- **涉及文件和符号**：
  - `Engine/Src/Render/Features/VolumetricFog.cpp:88-105,312,330,414,426` & `VolumetricFog.h:142,172`（停用 MaxZ 加载与持有）
  - `Engine/Inc/RHI/Types/{Buffer.h:33, Texture.h:56}`（恒等 `NormalizeBufferDesc`/`NormalizeTextureDesc`）
  - `Engine/Inc/Render/Features/RenderFeature.h:55-67`（单实现 `IRenderPass`）、`Engine/Inc/Framework/Interface/IRuntimeModule.h`（0 多态 `IRuntimeModule`）、`Engine/Inc/Framework/Parser/TextParser.{h,cpp}`（`ITextParser`+`INIParser`+`JSONParser`，`Font.cpp:289` 迁至 RapidJSON）、`Engine/Inc/Framework/Parser/AssetParser.h`（`TStaticAssetLoader`/`TStaticMeshLoader`/`TStaticTextureLoader`）
  - `EditorLayer.cpp`（每帧空跑 IK 求解器、ImGuizmo 死字段、5 个无效复选框、`ShowThreadPoolView`、硬编码 `D:/BaiduNetdisk/.../3.wav`）、`EditorApp.cpp:2770`（旧 INI 注释块）、`ResourceBrowser.cpp:252`（修复静态 `s_sprite_previews` GPU 纹理缓存泄露）
  - `JsonArchive.cpp:261-516`（~216 LOC 死方法）、`ResourceMgr.h/.cpp`（~130 LOC 死函数/字段 + 空 `MigrateLegacyAssetDocuments`）、`ThreadPool.h:64,118,128,170,179`（只写 `s_is_inited` 与 `_timers`）、`BuildAssetGraph.cpp:72`（`IsZeroGuid`）、`CookPipeline.cpp:536`（`DomainName`）
  - `Renderer.h/.cpp` & `CommonPasses.{h,cpp}`（4 个未赋值 `RTHandle`、死 Tick/Resize 钩子、`CopyColorPass` 浪费的 GPU CB、`UploadParamsGPSO`）
  - `dxhelper.h`（11 个死样例函数）& `dxrhelper.h`（~135 LOC 死代码）；`DDSParser.cpp:6-7` 移除对 `D3DContext.h`/`dxhelper.h` 的跨层 include；`StreamlineDx12Bridge.cpp:106-547` 拆回 `Engine/Src/Render/StreamlineSR.cpp`
  - `Scene.h:98-108`、`Misc.h`（`Buffer.h:330` 改用 `NonCopyable` 后直接删 `Misc.h`）、`Serialize.h`（`TextOArchive`/`TextIArchive`/`IndentBlock`）、`FileWatcher.cpp:159,389`（直调 `PathUtils::FormatFilePath`）、`AssetBrowserOperations.cpp:39,221`（合并 `TrimNameCopy`）
  - `Engine/Src/Framework/Script/ScriptSystem.cpp:899-915`（**已确认移除** Lua PascalCase 生命周期回退）及 `Test/ScriptRegression.cpp` 对应旧用例
- **当前实现的问题**：掩盖真实有效路径、浪费 GPU/CPU 与 Shader 加载资源，并保留大量只增阅读成本的空壳接口与转发层。
- **推荐修改方案（激进精简，不留兼容壳）**：
  1. 直接删除所有已验证死代码、MaxZ 加载链、恒等 `Normalize*Desc`、纯转发包装与 Lua PascalCase 回退；
  2. 直接内联 `IRenderPass` 至 `RenderPass`，移除 `IRuntimeModule`，将 `Font.cpp:289` 迁至 RapidJSON 后整套删除 `TextParser.{h,cpp}`；
  3. `WireFramePass` 直接改为绑定 `rendering_data._rg_handles`（或若不再需要线框模式则整体删除）。
- **影响范围**：各自模块内部实现、`Font.cpp`、`Test/ScriptRegression.cpp`、`Rhi{Buffer,Texture}TypesSmoke`。
- **风险**：**低-中**（均为内部或已确认可删接口；`VolumetricFog` 删除 MaxZ 后确认活跃 fog pass 无变化）。
- **验收方式**：`cmake --build --preset build-debug` 通过；运行 `Test` 反射/序列化/脚本/`Rhi*TypesSmoke`/字体加载烟测；验证 `VolumetricFog` 活跃 pass 未受影响。

#### P1-3：统一高频跨模块基础 Helper（Hash/摘要、JSON 输出、StringUtils、Mesh 文档装配、`GetAsset(Guid)`）
- **问题描述**：FNV-1a（20+ 处）与 BuildPipeline `HashFile`（2 处）、JSON 手工转义（4 处且规则互不一致）、`ToLower`（17+ 处）、二进制 Artifact 读写（4 处）、`MeshAssetHandler`/`SkeletonMeshAssetHandler` 保存装配（2 处）、`FindAssetByGuid` O(N) 扫描（4 处）、`LoadAssetDocument`（2 处漂移副本）重复严重。
- **涉及文件和符号**：
  - `Engine/Inc/Framework/Common/Hash.hpp` + `Engine/Inc/RHI/Types/Hash.h` + `Engine/Src/BuildPipeline/{CookPipeline.cpp:66, PackageManifest.cpp:748}`
  - `Engine/Src/BuildPipeline/CookPipeline.cpp:671`、`Engine/Src/Render/ImageCapture/ImageCaptureService.cpp:73`、`Editor/Src/Automation/{AutomationSession.cpp:14, AutomationJson.cpp:62}`
  - `Engine/Inc/Framework/Common/Utils.h`（去 `<Windows.h>`、去 `static` 改 `inline`、移出 `Permutations`/`IsNumeric`、对齐 `Trim` 空白契约）
  - `Engine/Inc/Framework/Common/ResourceMgr.h`（补充 `GetAsset(const Guid&)`）
  - `Engine/Src/Assets/`（统一 `BinaryBlobReader/Writer`、单份 `LoadAssetDocument`、抽取 `PopulateMeshAssetDocument` 消除两类 Mesh `Save` 重复）
  - `Engine/Src/Platform/Clipboard.cpp` + 3 个 Editor Widget（改用 `Platform/Clipboard.h` 脱离 `imgui.h`）
- **当前实现的问题**：同一基础操作存在多套互相漂移的实现（JSON 控制字符转义不全、`HashFile` 失败清零行为不一、`LoadAssetDocument` 缺异常捕获），且 `FindAssetByGuid` 为 O(N) 扫描。
- **推荐修改方案（直接替换旧副本）**：
  1. 建立 `Fnv1a64`/`Fnv1a32` 原语并一次性替换全部 20+ 副本；`CookPipeline` 直接复用 `PackageManifestReader::HashFile` 并统一失败清零 `size`；
  2. 直接删除 `CookPipeline`/`ImageCaptureService`/`AutomationSession` 的 3 份手工 JSON 转义，Engine 侧改用 RapidJSON Writer，Editor 侧统一走 `AutomationJson`（并补全 `U+0000–U+001F` 控制字符转义）；
  3. 清理 `Utils.h` 后一次性迁移 16+ 处 `ToLower` 副本；迁回 `Permutations` 到 `Shader.cpp`、`IsNumeric` 到 `UI/Basic.cpp`；
  4. `Assets` 内抽取 `PopulateMeshAssetDocument` 与 `BinaryBlobReader/Writer`；`ResourceMgr` 暴露 `GetAsset(const Guid&)` 替换 4 处 O(N) 遍历；3 个 Widget 改用 `Clipboard::SetText`。
- **影响范围**：`Engine/{Framework,Assets,BuildPipeline,Render,RHI}` 与 `Editor/{Widgets,Automation,Inspector}`。
- **风险**：**中**（JSON 转义与文件摘要需严格做 round-trip 与既有缓存一致性验证）。
- **验收方式**：`cmake --build --preset build-debug` 通过；验证 `Test/CheckRhiPublicHeaders.py --compile`、`PackageVerificationSmoke`、两类 Mesh 保存重载 round-trip，以及包含引号/反斜杠/全部 `U+0000–U+001F`/中文/`u64` ID 的 JSON round-trip。

#### P1-4：收敛 Editor 属性行/主题样式/3D 预览操控，消除 115+ 处暗色硬编码
- **问题描述**：资产编辑器中 5–8 处重复实现 `AddSectionTitle`/`AddPropertyRow`/`StyleText`/`AddInfoRow` 与 3D 预览相机操控，且 `AssetEditorLayout.h` 等大量硬编码暗色 RGB，直接破坏 B1 Light 主题契约。
- **涉及文件和符号**：
  - `Editor/Inc/Inspector/ComponentEditorHelpers.h`、`Editor/Inc/Common/{AssetEditorLayout.h, EditorUIHelpers.h, EditorPopup.h}`
  - `Editor/Inc/Widgets/StyleThemeEditor.h`（拆出 `EditorTheme.h`）、`Editor/Src/Widgets/StyleThemeEditor.cpp`
  - `Editor/Inc/Animation/AssetPreviewViewport3D.h`
  - 8 个 `Editor/Src/Editors/*Editor.cpp`、`Editor/Src/Inspector/ComponentEditors/{Collider,RigidBody}ComponentEditor.*`、`Editor/Inc/Editors/SpriteAtlasEditor.*`
- **当前实现的问题**：违背 `Doc/architecture/ui-design-system.md` 的 B1 Light/Dark 共用契约，新增控件或主题调整需修改 8–10 个文件。
- **推荐修改方案（直接统一并淘汰旧头）**：
  1. 以 `ComponentEditorHelpers.h` 为唯一表单入口（增加可选 `label_width` 参数保留资产编辑器 `78` 与 Inspector `120` 的布局列宽差异），一次性替换 8 个资产编辑器的私有行/标题/暗色硬编码，**直接删除** `AssetEditorLayout.{h,cpp}` 与空转发头 `EditorUIHelpers.h`；
  2. 将 `EditorTheme` 公共 API 拆至 `Editor/Inc/Common/EditorTheme.h`，删除 `StyleThemeEditor.{h,cpp}` 中的全部死窗口代码；
  3. 封装 `AssetPreviewViewport3D::BindViewportInput` 替换 6 处重复相机拖拽逻辑；
  4. 删除空壳包装 `SpriteAtlasEditor`、`ColliderComponentEditor`、`RigidBodyComponentEditor`，将 `PopupMenuAction` 改为 `using PopupMenuAction = UI::MenuEntry;`。
- **影响范围**：`Editor/Editors`、`Editor/Inspector`、`Editor/Widgets`、`Editor/Common`。
- **风险**：**低-中**（涉及 UI 外观，需在 B1 Light 与 B1 Dark 双主题下做视觉验证）。
- **验收方式**：`cmake --build --preset build-debug` 通过；按 `Doc/editor-theme-visual-validation.md` 在 B1 Light/Dark 下抽查资产编辑器与 Inspector。

#### P1-5：激进精简 Automation 重复 Helper、死方法、冗余别名与过时测试载荷
- **问题描述**：Automation 各服务间重复手写参数提取、向量转换与 `CommandResultToAutomation`，且保留多个零调用方法、冗余别名（`memory.status`、`cpu_render_recording_ms`）、空元数据（`_output_schema`/`_specialized`）以及 25+ 个测试脚本中的失效 `allow_write` 载荷。
- **涉及文件和符号**：
  - `Editor/Src/Automation/{AutomationCaptureService, AutomationEditorService, AutomationSession, AutomationSceneService, AutomationGameplayService, AutomationWriteService, AutomationDestructiveService, AutomationContentService, AutomationBatchRunner, AutomationAdapter, AutomationReflectionService, AutomationBuildProfileService}.cpp`
  - `Editor/Inc/Automation/{AutomationRegistry.h, AutomationAdapter.h, AutomationBatchRunner.h}`
  - `Editor/Src/BuildPipeline/BuildVerification.cpp`、`Test/BenchmarkMeasurementContractTests.py`、`Test/RenderCpuBenchmarkReportTests.py`、`Test/*.py|*.ps1|*.mjs`
- **当前实现的问题**：命令维护成本高、MCP 发现载荷充斥空字段、单位误导的 `_ms` 别名与失效权限字段误导新脚本。
- **推荐修改方案（一步收口）**：
  1. 在 `AutomationTypes.h` 增加参数读取 Helper，复用 `AutomationReadModel` 的向量转换，删除同文件重复的 `SurfelGIFeature` 查找与 `CommandResultToAutomation` 副本；
  2. 直接删除 `render.surfel_spawn_once`、`render.surfel_debug_{load,clear}_fixture`、`render.texture_sampling`、`reflection.get_type_schema`、`memory.status` 别名（同步改 3 份文档）、`kOffscreenSceneCapture`、`AutomationAdapterRegistry::_specialized`、`_output_schema`、`_m6/_m1/_m5` 未用选项、`Test/E2E/space-shooter` 失效回退与 `BuildVerification::VerifyPackage`；
  3. 同步迁移 2 个 Python Benchmark 契约测试后直接删除 `cpu_render_recording_ms` 别名；批量清理 25+ 个 `Test/` 脚本中的死 `allow_write`/`allow_destructive` 字段（服务端忽略逻辑与 `TestAutomationTransport` 安全单测保持不动）；
  4. 将 `AutomationBuildProfileService` 合并回 `AutomationContentService`。
- **影响范围**：`Editor/Automation`、`Test/Src/TestAutomation*.cpp`、`Test/PackageVerificationSmoke.cpp` 及相关 Python/PS1 验收脚本。
- **风险**：**低-中**（保留对外活跃的 MCP 核心方法签名与 `AutomationPermissionSet` 安全策略）。
- **验收方式**：`cmake --build --preset build-debug` 通过；运行 `TestAutomationAdapter`、`TestAutomationTransport`、`AutomationConsoleBridgeSmoke`、`PackageVerificationSmoke` 及 2 个 Benchmark Python 契约测试。

---

### P2 — 跨模块/多阶段深度迁移（建议立项拆分式 ExecPlan 激进推进）

#### P2-1：终结 Render / RHI 双 Descriptor 与双轨纹理加载（独立多阶段 ExecPlan）
- **问题描述**：`GPUBuffer`/`Texture` 与 `Legacy{Buffer,Texture,Format,Sampler}.h` 长期并存导致 DX12 后端仍消费旧 `_desc` 生成默认 view/counter、`GpuResource.cpp:305` telemetry 仍读 `GetLegacyDesc()`；同时 `ResourceMgr::LoadExternalTexture` 仍走 `ITextureParser` 而非 `TextureImporter`。
- **涉及文件和符号**：`Engine/Inc/Render/{Texture.h, Buffer.h, Legacy*.h}`、`Engine/Src/Render/{GpuResource.cpp, Buffer.cpp, Texture.cpp, FrameResource.cpp, RenderGraph/RenderGraph.cpp}`、`Engine/Src/RHI/DX12/D3DBuffer.cpp:306`、`Engine/Src/Framework/Common/ResourceMgr.cpp:1840-1925`、`Engine/Src/Framework/Parser/{Png,HDR,DDS}Parser.cpp`。
- **当前实现的问题**：物理描述、view/counter 策略、attachment 语义混杂在旧描述结构中，持续拖累 RenderGraph 与 RHI 演进；双轨纹理加载要求维护两套解码代码。
- **推荐修改方案（明确终态，不保留长期过渡层）**：
  1. 先删除生产零调用的 `LegacyFormat.cpp::GetFormatChannel` 与 3 参 `LoadExternalTexture`；将 2 参 `LoadExternalTexture` 彻底切到 `TextureImporter` 解码管线并**整套退役 `ITextureParser` 与 `Png/HDR/DDSParser`**；
  2. 为 `RHI/Render` 物理描述收敛建立专项拆分式 ExecPlan：按“默认 view/counter owner → telemetry 数据源 → FrameResource / RenderGraph transient pool → 删除旧 `LegacyBuffer`/`LegacyTexture` 桥与冗余物理字段”四步彻底收尾（保留纯 authoring/序列化字段）。
- **影响范围**：`Engine/Render`、`Engine/RHI/DX12`、`Engine/Assets`、`Engine/Framework`。
- **风险**：**高**（涉及 GPU 生命周期、Fence、RenderGraph 状态机与资产加载）。
- **验收方式**：分阶段独立验收：RHI descriptor/view/pool 烟测、`CheckRhiPublicHeaders.py --compile`、资产/外部纹理加载烟测与 `ailu-render-frame-validation` 画面验收。

#### P2-2：协同清理跨资产/跨工具历史债（枚举别名、Shader 拼写、`ResourceMgr` 注册 API、Benchmark 旧链路）
- **问题描述**：`AssetCommon.h` `kHard`/`kSoft`/`kEditorOnly`、`Shader.h:85` `kNevel` 与 `AiluShaderTools` `//info bein`、`ResourceMgr` 新旧双注册 API、`Player` `loose_compat` 与旧 Benchmark Comparator 属于跨文件/跨工具历史债。
- **涉及文件和符号**：`Engine/Inc/Assets/AssetCommon.h:32`、`Engine/Res/**/*.alasset`、`Engine/Inc/Render/Shader.h:85`、`Tools/AiluShaderTools/src/parser.ts:99`、`ResourceMgr.cpp:2967,3039`、`Test/NativeSdkConsumer/Main.cpp`、`Player/Src/PlayerApp.cpp:267`、`Test/{RunBenchmark,SummarizeRhiPipeline,BenchmarkCoreTests}.py`。
- **当前实现的问题**：旧拼写与旧 API 持续污染新资产与新测试，增加学习与维护负担。
- **推荐修改方案（一次性协同迁移）**：
  1. 编写离线脚本一次性迁移仓库内内置资产/模板的 `kSoft`/`kHard`/`kEditorOnly` 后删除枚举别名；
  2. 同步迁移 `Shader.h/.cpp`（`kNevel`→`kNever`）、全部内置 `.hlsl` 与 `Tools/AiluShaderTools`（移除 `//info bein`）；
  3. 统一 `ResourceMgr` 注册/注销所有权并迁移 `NativeSdkConsumer` 与内部调用；
  4. 将 `E2eBenchmark.py`/`ProbePlayerBenchmark.py` 切到 `manifest_v1` 后退场 `loose_compat` 与旧 Benchmark Comparator。
- **影响范围**：内置资产/Shader、`Tools/AiluShaderTools`、`Test/NativeSdkConsumer`、`Player`。
- **风险**：**中**（必须资产、引擎、工具同批迁移，不可单边修改）。
- **验收方式**：`build-debug` + Shader 工具单测 + `NativeSdkConsumer` 编译运行 + `Player` `manifest_v1` 基准验证。

#### P2-3：拆分超大单体文件与清理 `UIStyles` 生成代码膨胀
- **问题描述**：`DockManager.cpp`（4,504 LOC）、`EditorLayer.cpp`（3,141 LOC）、`EditorApp.cpp`（2,913 LOC）、`UIStyles.gen.cpp`（7,026 LOC）体量过大，`ResourceMgr.h:16-24` 仍包含多个上层头文件。
- **涉及文件和符号**：`EditorApp.{h,cpp}`、`EditorLayer.{h,cpp}`、`DockManager.cpp`、`UIStyles.h`、`UITheme.h`、`CommandBuffer.cpp`（评估去 Pimpl）、`ResourceMgr.h:16-24`。
- **当前实现的问题**：修改局部功能易触发大范围重编译与耦合；`EditorApp` 兼任 Launcher 控制器；`EditorLayer` 将核心工具栏与大量 ImGui 调试面板混在单文件内。
- **推荐修改方案**：拆出 `LauncherController`；将 `EditorLayer` 中**确认暂保留的** ImGui 调试窗口拆分为独立文件 `EditorDebugImGuiPanels.cpp`（保持功能不变但降低 `EditorLayer.cpp` 耦合）；移除 `UITheme` 未使用的 3 张样式表与 10 个死 `Set*Style`；逐步将 `ResourceMgr.h` 的重型上层包含改为前向声明。
- **影响范围**：`Editor`、`Engine/UI`、`Engine/Framework`。
- **风险**：**中**（涉及生命周期与主题反序列化，需逐项小步验证）。
- **验收方式**：`cmake --build --preset build-debug` + Editor 启动/切换项目/关机内存泄漏检查 + B1 Light/Dark 视觉验证。

---

## 7. Keep As Is

以下实现表面看似重复、多层或过度拆分，但均有明确的架构边界、生命周期或外部兼容价值，**不建议合并或扁平化**：

1. **`RHI/Types/*` 与 `Render/*` 描述符并行，以及现阶段 `Legacy{Texture,Buffer,Format,Sampler}.h` 桥接层**  
   - **原因**：`RHI/Types/*` 受 `Test/CheckRhiPublicHeaders.py --compile` 严格守护，必须保持零 DX12 SDK 与零 Framework 依赖；而 `Render/*`（`EALGFormat`、`TextureDesc`、`SamplerDesc`）承载序列化资产 ABI 与 `RenderGraph` 上层语义。未完成上层迁移前必须维持该桥接层（仅删除生产零调用的 `GetFormatChannel`）。
2. **`RHIDevice` / `RHIQueue` / `RHISwapchain` / `GraphicsServices` 薄转发服务**（`D3DDevice.cpp`, `D3DQueue.cpp`, `D3DSwapchainService.cpp`, `D3DGraphicsServices.cpp`）  
   - **原因**：它们对外暴露 SDK-free 的 RHI 服务接口，同时刻意保持 `D3DContext` 作为原生设备/队列/Fence 生命周期的唯一所有者，避免引入第二套资源注册表（`Doc/architecture/rhi-dx12.md:3-55`）。
3. **`LightTransport` CPU 适配器与极小头 `TransportMath.h`（4 LOC）**（`CpuTraceSceneAdapter`, `CpuTextureSnapshotAdapter`）  
   - **原因**：严格隔离纯 CPU 确定性光线追踪参考求解器与 Engine `Scene`/`ECS`/`Material`/GPU 资源/`DirectXTex`；`TransportMath.h` 集中封装共享 `.hlsli` 相对路径供 4 个消费端复用。
4. **`RenderGraphImageCaptureBridge` 与极小解耦头/TU（`VolumeTexturePreviewTypes.h` 8 LOC、`D3DDeviceCaps.h` 11 LOC、`GraphicsAnalyzerPreviewState.cpp` 11 LOC、`ResourcePool.cpp` 13 LOC）**  
   - **原因**：分别用于隔离 RenderGraph 调度与截图编码策略、打破循环/重依赖、避免无头模型单测 `GraphicsAnalyzerModelSmoke` 拉入 `EditorApp.h`，以及让模板头 `ResourcePool.h` 不必直接 `#include "Render/GraphicsContext.h"`（`ResourcePool.cpp` 虽小但是有价值的头文件依赖防火墙）。
5. **`AssetRegistry` 与 `ResourceMgr` 分离**  
   - **原因**：`AssetRegistry` 已承担稳定句柄、Revision、依赖图与原子发布职责（`Doc/architecture/asset-system.md:86-179`），绝不应为了“减少类数量”合并回已经过重的 `ResourceMgr`。
6. **`AiluMath` 独立目标与极小 `Framework/Core` 别名头（`Array.h`, `Vector.h`, `Types.h`, `String.h`）**  
   - **原因**：`AiluMath` 作为独立可安装 SDK（`Ailu::Math`）显式导出这些极小头以保持零运行时依赖（`AiluMath/CMakeLists.txt:36`、`Doc/architecture/math-library.md`）；独立生成器 `AiluHeadTool` 也因须先于 Engine 编译而不应反向链接 Engine 复用 `Trim`/`Split`。
7. **多套分配器与任务池分层（`HeapAllocator`/`LinearAllocator`/`ScratchAllocator`/`LinearMemoryResource`/`FrameMemoryResource` 与 `JobSystem`/`Core::ThreadPool`）**  
   - **原因**：分别对应不同的回收生命周期、线程/模块归属（不能把 Render 帧槽依赖引回 Framework）与调度等待契约，并非重复造轮子。
8. **Engine UI 与 Editor UI 边界、B1 Light/Dark 独立主题资产、各专用资产编辑器**  
   - **原因**：Engine UI 保持零 ImGui / 零 Editor 依赖；各资产编辑器（Widget、Sprite、AnimationClip、BlendSpace、AnimationController）领域交互迥异，只应共享表单/样式/3D 预览辅助函数，不应把编辑器本身强行抽象成大一统通用框架。
9. **序列化文档历史版本迁移（`AssetDocument.h`、`UISlot.h`）与 `BlenderLiveLink` 协议 v1 兼容、`AiluAgentPlugin` C-ABI 边界**  
   - **原因**：分别守卫磁盘历史资产、外部 Blender 插件协议与插件 DLL 隔离边界。
10. **多实现真实抽象接口（`IAudioBackend`：`MiniaudioBackend`/`NullAudioBackend`；`IBuildReporter`；`IAutomationTypeAdapter` 去除死 `_specialized` 后的主体；`AutomationConsoleBridge`）**  
    - **原因**：存在真实的运行时/无头测试多态替换或单一注册表多端复用价值。
11. **已确认按计划/阶段保留项（见 §1.4）**  
    - **`Engine/Inc/Audio/AudioEventDocument.h`**：有后续音频事件资产持久化计划，保留不删。
    - **活跃 ImGui 调试窗口**（`EditorLayer` `"Common"`、`ResourceBrowser` 等）：现阶段保留供日常调试使用（仅清理 0 调用死窗口 `ShowStyleThemeEditorWindow`、废弃 `ImGuizmo`/`ImNodes`，并修复 `ResourceBrowser` 静态纹理泄露）。
    - **`SurfelGIComponent` 15 个 `[Legacy / No Effect]` 字段**：磁盘序列化与现有 Inspector 面板均暂保留。

---

## 8. Overall Assessment

1. **当前代码库最主要的复杂度来源**  
   - **未收尾的半迁移遗留**（`D3DConvertUtils`、`ComputeShader::Bind`、ImGui/ImGuizmo/ImNodes、`TextArchive`/`JSONParser`、`AIAssistant`、`Exp/`、`RenderQueue`）；  
   - **Editor 与 Test 边界混杂**（7,300+ LOC 验收驱动和 4 处 `../../Test/` 反向包含进入生产 `Editor.exe`）；  
   - **基础原语缺少统一轻工具引发的横向复制**（Hash、字符串处理、JSON/Automation 参数解析、Editor 表单与 3D 预览操控）；  
   - **数个超 3,000–4,500 LOC 的巨型单体文件**（`DockManager.cpp`、`AutomationBatchRunner.cpp`、`D3DContext.cpp`、`ResourceMgr.cpp`、`EditorLayer.cpp`、`AssetHandlers.cpp`、`EditorApp.cpp`）。

2. **最值得优先清理的模块**  
   - **第一梯队（最高性价比）**：`Engine/RHI/DX12`（`Exp/`、`DXRSample`、`D3DShader` 死代码与重复根签名、`dxhelper`/`dxrhelper`）、`Editor/Widgets`（`EditorLayer`、`StyleThemeEditor`、`CommonView`、`InputLayer`、`AIAssistantWindow`、`ObjectDetail.h` 宏冲突）、`Editor/Automation` & `Editor/Launcher`（隔离测试驱动与清理死命令）。  
   - **第二梯队**：`Engine/Framework` & `Engine/Objects`（修复 `Utils.h`/`JsonArchive.cpp` 真实 Bug、删除 10+ 死头文件与 `JsonArchive`/`ResourceMgr` 死代码）、`Editor/Editors`（统一主题感知表单与 3D 预览输入，修复 Light 主题硬编码）。

3. **可以直接删除的代码（高确定性、零生产依赖）**  
   - 32 个全注释/零引用/空壳文件（~2,300+ LOC，见 §5.1）以及 0 调用的 `LauncherHandoffSmoke.{h,cpp}`（1,370 LOC）与 5 个 Launcher 烟测/故障注入 CLI 开关；  
   - `VolumetricFog` 停用的 MaxZ 加载链与 `_max_z_cs` 成员、`ThreadPool` 只写 `s_is_inited`/`_timers`、`BuildAssetGraph::IsZeroGuid`、`CookPipeline::DomainName`；  
   - `RHI/Types` 恒等 `NormalizeBufferDesc`/`NormalizeTextureDesc`、`FileWatcher` 路径转发、`AssetBrowserOperations` 内部转发、四份 `CMakeLists.txt` 的死递归分支；  
   - `D3DShader.h/.cpp` 中 ~380 LOC 死转换函数与 2 参 `ComputeShader::Bind`；  
   - `JsonArchive.cpp` ~216 LOC 死方法、`ResourceMgr.cpp` ~130 LOC 死 Helper 与空 `MigrateLegacyAssetDocuments`；  
   - `StyleThemeEditor.cpp` ~370 LOC 死窗口、`EditorApp.h` `TestObj`、`EditorLayer.cpp` 空跑 IK/ImGuizmo 残留与 5 个死复选框；  
   - `dxhelper.h` / `dxrhelper.h` ~250 LOC 死微软样例代码；  
   - 单实现零多态接口 `IRenderPass`、`IRuntimeModule`、`ITextParser`/`INIParser`/`JSONParser`（`Font.cpp` 切 RapidJSON 后整删 `TextParser`）、`TStaticAssetLoader` 及 `Misc.h`（`NonCopyble`）；  
   - `ImGuizmo` / `ImNodes` 编译集成与上下文初始化；  
   - `ScriptSystem.cpp:899-915` 的 Lua PascalCase 生命周期回退（同步更新 `Test/ScriptRegression.cpp`）；  
   - `Automation` 中的 `render.surfel_spawn_once`、`render.surfel_debug_{load,clear}_fixture`、`render.texture_sampling`、`reflection.get_type_schema`、`memory.status`、`cpu_render_recording_ms`（迁移 2 个测试后）、`kOffscreenSceneCapture`、`AutomationAdapterRegistry::_specialized`、`_output_schema`、`BuildVerification::VerifyPackage`。

4. **值得建立统一实现的基础设施（小而克制，避免巨型 Utility）**  
   - `Hash.hpp` + `RHI/Types/Hash.h` 极简 FNV-1a 64/32 原语，以及 `BuildPipeline` 统一文件摘要入口；  
   - RapidJSON Writer（Engine）+ 补全 C0 控制字符的 `AutomationJson`（Editor），淘汰 3 份手工 JSON 转义；  
   - 修复并去 `<Windows.h>` 化的 `StringUtils`（修正后的 `Equal`/`Split`、`ToLowerAscii`/`Trim`）；  
   - `ResourceMgr::GetAsset(const Guid&)`（消除 4 处 O(N) 线性扫描）；  
   - `Engine/Src/Assets/` 模块私有 `BinaryBlobReader/Writer`、单份 `LoadAssetDocument` 与 `PopulateMeshAssetDocument`；  
   - `Editor` 主题感知属性表单（保留可配置 `label_width`）+ 颜色选择器 Helper 与 `AssetPreviewViewport3D` 输入绑定 Helper；  
   - `AutomationTypes.h` 轻量参数读取 Helper 与统一 `AutomationReadModel` 向量转换。

5. **不建议进一步抽象的区域**  
   - 不要把所有 Helper 堆进一个庞大的全局 `Utils` 模块（如 `Algorithm::Permutations`、Artifact 读写、`BuildPipeline` 路径检查、独立 `AiluHeadTool` 工具均应保持独立）；  
   - 不要合并 `RHI/Types` 与 `Render` 描述符，不要合并 `AssetRegistry` 与 `ResourceMgr`，也不要合并不同生命周期的 Allocator / `JobSystem` / `ThreadPool`，同时保留 `ResourcePool.cpp` 头文件隔离；  
   - 不要为了减少文件数而把 8 个专用 `AssetEditor` 强行抽象成通用元编程编辑器；  
   - 严格遵守 §1.4 已确认保留项（磁盘资产 Schema 迁移、BlenderLiveLink v1、`AudioEventDocument.h`、活跃 ImGui 调试窗、`SurfelGIComponent` 旧字段）。

6. **建议的后续清理顺序（更激进、直接收尾）**  
   - **阶段 1（缺陷止血 + 整批删死代码，1–2 天）**：同步执行 **P0-1**（修 `Utils.h::Equal` + 改 `Shader.cpp` 38 处、`JsonArchive` 8B 缓冲、`ObjectDetail.h` 宏冲突、头文件去全局 `using`）与 **P1-1**（删 32 个死文件 + 重写四份 CMakeLists 去死分支/去重复源 + 删 `ImGuizmo`/`ImNodes`）。  
   - **阶段 2（核心大文件与 RHI 瘦身，2–3 天）**：执行 **P0-3**（清 `D3DShader` 死代码与合并 3 份 Bindless 根签名）与 **P1-2**（删 `VolumetricFog` MaxZ 链、`ThreadPool`/`EditorLayer`/`JsonArchive`/`ResourceMgr`/`Renderer`/`CommonPasses`/`dxhelper` 死代码、恒等 `Normalize*Desc`、单实现旧接口与 Lua PascalCase 回退，并修 `ResourceBrowser` 静态缓存泄露）。  
   - **阶段 3（边界硬隔离 + 高频去重，3–4 天）**：执行 **P0-2**（删 `LauncherHandoffSmoke` 与 5 个死 CLI 开关、彻底清除 `../../Test/` 反向包含、隔离 Release 测试驱动）+ **P1-3**（统一 Hash/JSON 转义/`StringUtils`/`Mesh` 文档装配/`Clipboard`/`GetAsset(Guid)`）+ **P1-5**（一步精简 Automation 死命令、别名与 25+ 测试脚本死载荷）。  
   - **阶段 4（Editor 主题统一 + 架构终局迁移）**：执行 **P1-4**（统一 Editor 表单/3D 预览并清除 115+ 暗色硬编码，配套 B1 Light/Dark 视觉验收），随后通过专项 ExecPlan 推进 **P2-1**（彻底终结 Render/RHI 双 Descriptor 与双轨纹理加载）、**P2-2**（跨资产/工具协同迁移旧枚举与拼写债）与 **P2-3**（拆分巨型单体文件）。


## 9. 2026-12-02 execution record

本轮在 master 提交既有基线 `0ea5818b` 后，落实主要 P0/P1 项并完成 Debug、针对性 CPU/GPU 和双主题原生 UI 验证。
实施范围、审计误判修正、失败后修复证据及剩余候选见 [执行记录](Doc/exec-plans/completed/codebase-hygiene/README.md) 和
[验证与限制](Doc/exec-plans/completed/codebase-hygiene/validation.md)。P2 专项未实施；默认 Mesh 预览材质、线框专项视觉及其余未测项不计为通过。

后续 P2 M1 已继续实现外部纹理解码、资产/Shader 拼写与 benchmark manifest 收敛，并修复 glTF 绕序、预览自遮挡与线框调度/附件。
Debug、相关 CPU、五项实际渲染、双主题原生预览及最终 paired Player 启动验证通过，详见
[M1 恢复验收](Doc/exec-plans/active/codebase-hygiene-p2/m1-resume-validation.md)。后续已用独立 Git 对象缓存完成最终差异检查和审阅，M1 通过；
ResourceMgr 注册 API 的独立 [M2](Doc/exec-plans/active/codebase-hygiene-p2/m2-resource-registration.md) 已完成：稳定 Asset owner、统一 cache/publication、跨域 alias 卸载及调用端生命周期迁移，
最终 Debug、CPU/内存、独立 SDK、paired Player 与受影响渲染/UI 范围验证通过。物理描述符及 Editor 大文件迁移仍属后续阶段，不计为完成。

2026-12-03 P2 M3 已验收：GPUBuffer 在创建入口将兼容 DTO 转为物理描述和 owner-held 默认视图/counter 策略，backend 与 inventory 不再消费旧 DTO。
纹理默认视图使用物理描述与显式单组 array 提示。相关生产 Debug、CPU、四项 DX12 与内存回归通过，详见 `Doc/exec-plans/active/codebase-hygiene-p2/m3-physical-owners.md`；
后续 M4 已完成 FrameResource/RenderGraph/temporary RT pool canonical request、key/lease 分离和旧物理桥退役：删除 LegacyBuffer.h/LegacyTexture.h 及有损 graph 旧查询，全部代码引用归零。
Debug、24 项回归闭环（保留过期 BC 测试断言的首跑失败与修正后复验）、13 项 DX12、内存 119+38 checks 与 M3/M4 四帧逐像素/逐字节对照通过。
详见 `Doc/exec-plans/active/codebase-hygiene-p2/m4-pools-physical-bridge-retirement.md` 与 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m4/acceptance.json。
资产/authoring DTO、LegacyFormat/LegacySampler 的有效序列化转换仍保留；不把退役物理桥等同整个 P2-1 所有后续能力完成。

2026-12-03 M5 已实现 EditorApp 的 Launcher UI/handoff 职责翻译单元、EditorLayer 的静态 ImGui debug facade、DockManager 的 workspace/layout/interaction/windows 与私有 node 拆分。
保持原 owner、static 存储期、Profile 创建/销毁点和布局 schema；Dock 79 个搬迁函数体与原始快照一致，Launcher 方法唯一性与生命周期另行审阅。
UITheme 仅删除十个零调用 setter。旧审计“三张死表”不成立：所有反射/序列化 maps 均保留，活跃 UIStyles 类型和 CommandBuffer Pimpl 也保留其当前边界。
ResourceMgr.h 的显式重型包含改为直接基础依赖和前向声明，并在 AssetHandlers/Shader 等实际使用方补直接 include；IParser 的传递重依赖仍属后续候选。
前置原生验证还发现 M4 Texture3D authoring 工厂默认 dimension 的兼容回归，已恢复旧 3D 工厂隐式选择语义，canonical 请求保持严格验证，并补实际创建/上传回归。
M5 最终自动验证见 [阶段记录](Doc/exec-plans/active/codebase-hygiene-p2/m5-editor-modules-and-headers.md)；用户明确自行完成 Launcher 关闭/Esc/项目交接、Dock 拖拽/布局保存、
Common 调试窗开关和 Light/Dark 主题往返。这组 UI 项保持待用户验证，不将已保存的基线截图、失败记录或未执行驱动计作最终通过。
