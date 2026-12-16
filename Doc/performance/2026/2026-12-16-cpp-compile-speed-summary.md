# AiluEngine C++ 编译速度优化总览与阶段性收敛（2026-12-14 ~ 2026-12-15）

> 性能工程收敛报告（Convergence Summary）
>
> 本文基于 `Doc/performance/2026/` 下原有 **26 份编译诊断、依赖治理与对比文档**及 1 份时间线图整理收敛而成；原零碎过程文档已在收敛后清理，原始采样产物与构建日志保留于 `F:/AiluEngine/TestArtifacts/`。
>
> **核心结论**：
> 1. **问题本质**：AiluEngine Debug `Editor` 完整构建中，编译前端（FE，重复头文件解析与模板实例化）长期占 FE+BE 累计工作量的 **86%–88%**；同时存在模块扫描开销、缺失 `Editor` PCH 以及 MSBuild 单节点串行阶段门槛。
> 2. **两台验证机上的整体观测**：
>    - **Machine A（i7-8700, 6C/12T）**：历经基线诊断 → P1/P2/AssetSystem/剩余热点隔离 → Round 2/3/Component 家族拆分 → Render/UI 依赖治理后，完整 Rebuild 墙钟从 **1031.525 s（17m 12s）** 降至 **432.926 s（7m 13s）**（累计 **-58.03%**），FE+BE 累计耗时从 **10142.207 s** 降至 **4116.299 s**（**-59.41%**），模板事件从 **13,214,685** 降至 **5,765,659**（**-56.37%**），模块扫描从 **207 次（223.135 s）** 降为 **0**。
>    - **Machine B（Ryzen 9 7950X, 16C/32T）**：从上述状态继续实施 Round 5（`Log`/`Utils`/`AssetDocument` 拆分/废弃 text `Archive` 等）、Round 6 M1–M4（`Undo`/`JsonArchive`/`SerializeSpecializations`/`AssetEditSession`）及 M5（`<future>` 私有 PCH）后，完整 Rebuild 墙钟从 **141.729 s** 降至 **114.884 s**（**-18.94%**；其中 MSBuild 主体 `134.719 s → 114.612 s`，**-14.93%**），FE+BE 累计从 **2542.751 s** 降至 **2030.143 s**（**-20.16%**），模板事件从 **5,874,720** 降至 **4,830,790**（**-17.77%**）。
> 3. **证据等级与限制**：构建耗时、ETW/Build Insights 事件数为 **Measured**（单次 Level 3 插桩热缓存 Rebuild 观测，无未插桩对照、冷 IO 基线或多次重复方差）；源码根因与依赖闭包为 **Analyzed**；单项优化在整体墙钟中的独立贡献不可直接通过累加头文件/模板 inclusive 时间推导；**Editor/Lua/序列化/旧资产/独立测试目标的运行时验收尚未执行**。

---

## 1. 测试基线与总览数据（严禁跨机器直接对比墙钟）

两批诊断分别在不同硬件与工具链上运行，均使用 `cmake --build --preset build-debug --target Editor -- /t:Rebuild`（12 工程闭环，C++20 `/Od /Ob0 /Zi /MDd /MP`，`Unity=OFF`，`Lua=ON`，`vcperf /noadmin /level3`，零 dropped 事件）：

### 1.1 Machine A：Intel Core i7-8700 演进轨迹（6C/12T，Win10，VS18 BuildTools MSVC `14.50.35717`，CMake 4.2.0）

| 阶段 | 对应诊断文档 | 墙钟 (s) | FE 累计 (s) | BE 累计 (s) | FE+BE 累计 (s) | TU / FE Pass | 模板事件数 | 关键里程碑说明 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| **A0 基线** | `2026-12-14-cpp-build-diagnosis.md` | **1031.525** | 8925.277 | 1216.930 | 10142.207 | 898 / 1105 | 13,214,685 | 含 207 次扫描（223.135 s）；Editor 无 PCH |
| **A1 首轮收敛** | `2026-12-15-cpp-build-diagnosis.md` (`rerun-4`) | **714.102** (-30.77%) | 5638.086 | 885.583 | 6523.670 (-35.68%) | 903 / 903 | 8,647,606 (-34.56%) | P1/P2 + `AssetSystem` + 剩余热点 + 构建修复；扫描归零 |
| **A2 午间复采** | `2026-12-15-current-cpp-compile-diagnosis.md` | **549.900** (-23.00% vs A1) | 4684.319 | 753.202 | 5437.521 (-16.65%) | 907 / 907 | 7,598,333 (-12.13%) | Round 2（`IParser`/`Streaming`/`Entity`/`GpuHandle`/`RenderFrameContext`） |
| **A3 组件拆分后** | `2026-12-15-optimized-cpp-compile-diagnosis.md` | **525.331** (-4.47% vs A2) | 4397.457 | 693.074 | 5090.531 (-6.38%) | 917 / 918 | 6,369,387 (-16.17%) | Round 3 + `Component.h` 拆为 13 家族头；4 项主阶段省 ~34.85 s，部分被噪声抵消 |
| **A4 Render/UI 后** | `2026-12-15-cpp-build-diagnosis-fresh.md` | **432.926** (-17.59% vs A3) | 3548.266 | 568.033 | 4116.299 (-19.14%) | 918 / 919 | 5,765,659 (-9.48%) | Render/UI 依赖治理（`Shader`/`Material`/`CommandBuffer`/`UI`/`ComponentEditorHelpers`）等 |

### 1.2 Machine B：AMD Ryzen 9 7950X 演进轨迹（16C/32T，Win11，VS2026 MSVC `14.52.37025`，CMake 4.3.2）

| 阶段 | 对应诊断文档 | 墙钟 (s) | MSBuild 主体 (s) | FE 累计 (s) | BE 累计 (s) | FE+BE 累计 (s) | TU / 实例 | 模板事件数 | 关键里程碑说明 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| **B1 同源基线** | `2026-12-15-cpp-compilation-diagnosis.md` | **141.729** | 134.719 | 2194.723 | 348.028 | 2542.751 | 918 / 919 | 5,874,720 | 同 A4 源码状态；含 7.010 s CMake regen |
| **B2 Round 5 后** | `2026-12-15-cpp-compilation-rerun.md` | **120.360** (-15.08%) | 120.115 (-10.84%) | 1893.712 | 296.052 | 2189.764 (-13.88%) | 931 / 932 | 5,109,620 (-13.02%) | `Utils`/`Log`/`AssetDocument` 拆家族/删旧 text `Archive`/`DrawSubmission` 等 |
| **B3 Round 6 M1–M4** | `2026-12-15-cpp-compilation-round3.md` | **146.127** (+21.41%) | 145.862 | 1922.432 | 312.891 | 2235.323 (+2.08%) | 933 / 934 | 4,991,168 (-2.32%) | **未测得整体加速**：`GLOB mismatch` 触发 `ZERO_CHECK` + `AHT -force` 占 +16.755 s，叠加运行波动 |
| **B4 Round 6 M5** | `2026-12-15-cpp-compilation-round4.md` | **114.884** (-21.38% vs B3) | 114.612 | 1745.212 | 284.932 | 2030.143 (-9.18%) | 933 / 934 | 4,830,790 (-3.21%) | 恢复增量 codegen（-16.778 s）+ Engine/Editor 私有 PCH 纳入 `<future>`（解析 `145 → 3`） |

---

## 2. 问题背景与诊断方法

### 2.1 为什么编译慢：四大结构性成本源

1. **前端重复解析占绝对主导（~86%–88%）**：约 900 个 TU 反复解析胖聚合头（`Texture.h`、`Component.h`、`AssetDocument.h`、`Scene.h`、`Type.h`、`Log.h`、`Utils.h`、`Shader.h`、`Material.h`、`Undo.h`、`JsonArchive.h`），并重复实例化其中的 STL 与反射容器。
2. **头文件内联非模板算法与隐式概念检查**：如 `Binding.h` 的 `NormalizeBindingLayout`、`Texture.h` 的 `DownSample`（含 `std::bind`，即便 `if (false)` 仍实例化）、`Mesh.h` 10 个隐式 `vector → span` getter、`Vector.hpp`/`Quaternion.h` 的 `std::format`，迫使每个包含者实例化整套 `<tuple>`、`<ranges>`/`<span>` 或 `<format>` 子图。
3. **公共头直接包含重型子系统与私有状态**：按值成员（如 `AssetSystem` 4 个子系统、`ScriptSystem` Lua `sol::state`、`Scene` 中的 `AssetDocument` 流式配置、`CoreType` 中的 `ShaderBindingLayout`）和公开注册表容器（`ObjectRegister`、`PageMgr`、`RenderTexturePool`、`DrawSubmission`）把 `fbxsdk.h`、`sol.hpp`、`Allocator.hpp` 等传遍上百个无关 TU。
4. **工具链与工程调度串行门槛**：基线缺少 `Editor` 私有 PCH，未显式关闭模块扫描（207 次扫描消耗 223.135 s FE，使 `Editor SetModuleDependencies` 达 28.372 s）；同时 MSBuild 单节点构建使 `AiluHeadTool → codegen → AiluMath → 第三方库 → Engine PCH/CL/Link → Editor PCH/CL/Link` 呈严格串行门控。

### 2.2 诊断与防退化基础设施（`Tools/BuildDiagnostics/`）

在诊断过程中沉淀了一套可复用工具链：
- **采样与解析**：`Capture-Compile.ps1` / `Analyze-Compile.ps1`（强制锁定 MSVC 14.52 `vcperf 2.7` + Build Insights SDK `1.4.2`）、`Write-CompileSummary.py`、`Write-CompileArchitecture.py`、`Compare-Compile.py`（含 `compile-instances` 区分同一 CPP 在不同目标的编译实例）、`Snapshot-CompileProjects.py`（检查 `.vcxproj` 是否误含 `-force`）。
- **静态边界守护**：`Check-HeaderBoundaries.py`（依据 `HeaderBoundaryContracts.json`，从最初 19 条扩展至 **80 条边界断言**）与 `Check-ComponentFamilies.py`（守护 13 个组件家族头文件间零交叉引用及 `Component.h` 内部零消费者）。

---

## 3. 核心优化机制与演进脉络

整个优化历程并非简单删 `#include`，而是围绕 **六类核心机制** 展开：

### 3.1 机制一：重型子系统 PImpl / 私有实现隔离

将消费者无需感知的完整运行期状态移入 `*Impl.h` 或 `.cpp`，公共头仅保留轻量接口、前向声明与必要值合同：
- **`AssetSystem`（P1/P2 后）**：31 个实例字段与 4 个按值子系统移入 `AssetSystemImpl.h`；公共 `AssetSystem.h` 保留薄模板入口并通过非模板私有 helper 转发至 `AssetSystem.cpp`；同步拆出 `AssetHandle.h`、`AssetRef.h`（绕过 `AssetRegistry.h`）、`AssetPublicationTypes.h`、`AssetLoadTypes.h`、`AssetCatalogTypes.h`、`AssetStorageTypes.h`。
- **`ScriptSystem`（P1/P2）**：Lua 状态、traceback、事件订阅与回调表移入 `ScriptSystemImpl.h`；`ScriptSystem.h` 改用 `sol/forward.hpp`（补充缺失的前向声明）；`sol::state` 在 `Impl` 中声明在最前、析构在最后，保持既有 `Finalize()` 逆序清理；事件绑定模板拆入按需引入的 `ScriptSystemLua.h`。
- **`EditorApp` / `D3DContext` / `UIRenderer` / `Undo`**：
  - `EditorApp.h` 前向声明 `Layer` 与各服务指针，切换至 `JobGroup` 轻量合同。
  - `D3DContext.h` 隔离 `d3dx12`、`Allocator`、描述符管理与 PSO 编译器；`D3DFormat.h` 仅保留 `dxgiformat.h` 与 `ID3D12Device` 前向声明。
  - `UIRenderer.h` 前向声明 `DrawerBlock` 与渲染资源，`Scope<TextRenderer>` 构造/析构移入 `.cpp`；7 处帧数组边界改用 `FrameConstants`。
  - `Undo.h`（Round 6 M1）将 16 个普通函数体（资产命令、JSON 快照、反射与场景命令）及 `Scope<ISceneCommand>` 析构移入新建 `Undo.cpp`，在 `.cpp` 显式 defaulted 移动构造/赋值（因用户声明析构会抑制隐式移动）。

### 3.2 机制二：胖聚合头按领域拆分（Value Contracts vs Resource/Registry）

把“仅描述值/句柄/ID 的轻量合同”与“完整资源/注册表/持久化定义”拆开，既减少解析量，也显著缩小头文件修改后的增量失效半径：
- **ECS 组件按 13 领域拆分（`component-family-split`）**：原 `Component.h`（含 26 组件、9 反射枚举、39 顶层类型）拆分为 `Engine/Inc/Scene/Components/*Components.h` 13 个无交叉依赖头文件（`Core`/`Mesh`/`Camera`/`Light`/`Environment`/`GI`/`Animation`/`Physics3D`/`Script`/`Audio`/`Terrain`/`Vfx`/`Sprite`），另拆出 `ComponentTypes.h` 使 `Physics2DComponents.h` 脱离 `Component.h`。旧 `Component.h` 仅作兼容聚合，内部消费者全部迁移完毕（`0` 内部直接引用）。
- **`AssetDocument` 按持久化域拆分（Round 5 M2）**：拆出 `AssetDocumentHeader.h`、`AssetHeaderProbeDocument.h` 及 `Engine/Inc/Assets/Documents/*Documents.h` 10 个家族头（将 `Script` 并入 `ShaderDocuments` 以避开 AHT 对 `Script*` 文件名的特殊 Lua 路径规则），65 个反射类型字段、默认值与元数据保持不变。后续 Round 6 M4 再拆出 `AssetDependency.h`、`AssetLoadResultTypes.h`、`AssetEditSession.h`，使文档头不再拉入全套 `AssetCommon.h`，只读编辑会话不拉入数据库与导入设置。
- **渲染与资产值合同拆分**：
  - Render / RHI：`FrameResourceConstants.h`、`TextureTypes.h`、`SamplerTypes.h` + `LegacySampler.h`、`BufferDataTypes.h`、`GpuHandle.h`、`GpuResourceRegistry.h`、`ShaderBindingLayout.h`、`PsoRuntimeTypes.h`、`CommandRecordingContext.h`、`CapturePassMetadata.h`、`RenderFrameContext.h`、`DrawSubmissionRegistry.h`、`CullingTypes.h`、`BillboardMaterials.h`、`TerrainRenderStatus.h`、`TerrainDerivedState.h`。
  - Infra / UI / Scene：`Utils.h` 拆出 `StringUtils.h`、`StringConversion.h`、`ThreadName.h`；`Log.h` 拆出 `LogMessage.h`、`LogAppender.h`；`Serialize.h` 拆出 `SerializeObject.h`、`PropertyObserverHandle.h`、`SerializationDiagnostics.h`；`IParser.h` 拆出 `ImportSettings.h` 并用 `AssetParser.cpp` 封装 `CreateMeshParser` 工厂；`Scene.h` 拆出 `SceneStreamingTypes.h` 与 `BVHNode.h`；`CpuPayload.h` 拆出 `CpuPayloadContext`；`Basic.h` 拆出 `UIStyleBasic.h` 与 `TextLayoutTypes.h`；`Entity.h` 拆出 `EntityTypes.h`；`Animation` 拆出 `SkinningTypes.h`；`JobSystem` 拆出 `JobGroup.h`。

### 3.3 机制三：非模板实现外置、类型擦除与死代码清理

- **普通函数与显式特化移入 `.cpp`**：
  - `RHI/Types/{Binding,PipelineDesc}.cpp`（`NormalizeBindingLayout` 与管线校验/哈希/序列化）；`Texture.cpp`（`TextureUtils`、`RenderTexturePool` 状态）；`Mesh.cpp`（10 个 span getter）；`Shader.cpp`（`SetTexture` 导出函数、`ComputeShader`/Shader 注册表方法）；`RenderGraph.cpp`（13 个非模板 `RenderGraphBuilder` 方法）；`VertexInputLayout.cpp`；`Type.cpp`（`MemberBuilder`、`PropertyInfo`、`Enum` 与注册表采用函数内静态变量避免 `.gen.cpp` 静态初始化顺序问题）；`Object.cpp`（`ObjectRegister` 互斥与集合）；`Allocator.cpp`（`AllocationTracker`，Debug 走系统堆防递归）；`UISlot.cpp`；`AssetDocument.cpp`（灯光与流式归档方法）；`ComponentEditorHelpers.cpp`（26 个自由函数 + 4 个成员方法）。
  - `JsonArchive.cpp` + `Serialize.cpp`（Round 6 M2–M3）：`JsonArchive.h` 去掉 `Type.h` 改为复用 `Serialize.cpp` 导出遍历 helper；`SerializeSpecializations.cpp` 承载 `Matrix`/`Color`/`Quaternion`/`Transform` 4 个全特化的 8 个普通方法体（开模板仍留头文件以访问完整 `JsonArchive`）。
- **类型擦除替代模板传播**：`GpuResource.h` 的 `Adopt<T>`/`Publish<T>`/`Ref` 删除器通过导出非模板入口 `Detail::AddGpuResource` / `ReleaseGpuResource` / `PublishGpuResourceHandle` 操作 `GpuResourceRegistry`，消除模板对完整注册表类型的依赖。
- **死代码清理**：经全仓审计确认旧文本 `Archive` 仅剩无效交叉调用，Round 5 M1 彻底删除旧文本 `Archive` 体系及 `Transform.h` 等残留操作符。

### 3.4 机制四：消除隐式高成本模板实例化

- **消除隐式 range → span 构造检查**：`Register::SystemView`（由 `std::ranges::ref_view` 改为显式 `std::span(data, size)`）以及 `Scene`、`CpuTraceScene`、`AnimationEvent` 共 8 个 getter 改为显式 `span<const T>(vec.data(), vec.size())`，避免在数百个 TU 触发 `_Span_compatible_range` / `contiguous_range` 概念检查。
- **擦除格式化与异步绑定模板**：
  - `Log.h` 保留薄 `format_args` 适配器并在 `Log.cpp` 中使用同步 `std::vformat`（在 call site 先检查级别再捕获 `source_location`）。
  - `Vector.hpp`（2/3/4D `float`/`double` `ToString`）与 `Quaternion::ToString` 统一路由至 `VectorFormatDetail::FormatVector4` / `VectorFormat.cpp`（注意使用独立命名空间 `VectorFormatDetail` 以防与 `ALMath` `using namespace Math` 冲突）。
  - `TextureUtils::DownSample` 从头文件移出，消除了 432 个 TU 对 `std::_Binder` 的实例化。

### 3.5 机制五：私有 PCH 边界与模块扫描关闭

- **关闭 C++20 模块扫描**：`Editor`、`EditorTestHarness`、`AiluHeadTool` 显式设置 `CXX_SCAN_FOR_MODULES OFF`（`Engine` 原已关闭），使总扫描次数 `207 → 0`，`Editor SetModuleDependencies` 从 `28.372 s` 降至 `0.138 s`（Machine A）。
- **建立与微调各目标私有 PCH**：
  - 新建 `Editor/Inc/EditorPch.h`（仅放稳定 Windows/STL 头，不 `REUSE_FROM Engine` 以免宏/导出定义污染）。
  - `Engine/Inc/pch.h` 补充高频 STL（`<variant>`、`<map>`、`<array>`、`<span>`、`<unordered_set>`），`<variant>` 解析耗时在 Machine A 从 `165.359 s (700 pass)` 降至 `0.329 s (3 pass)`。
  - Round 6 M5 将 `<future>`（内部拉入 `ppltasks.h`）同时加入 `Engine/Inc/pch.h` 与 `Editor/Inc/EditorPch.h`（保留业务头自足性），在 Machine B 上使 `<future>` 解析事件从 **145 次（28.728 s）降至 3 次（0.305 s）**（仅剩两份 PCH 创建及 `SKIP_PRECOMPILE_HEADERS` 的 `ImGuiBackendAdapter.cpp`）。
  - **严格约束**：不向 PCH 放入易变业务头（`Engine/Inc/pch.h` 影响 **480** 个源码，改动会触发半数工程重编；`EditorPch.h` 影响 **208** 个）。

### 3.6 机制六：AiluHeadTool（AHT）与 CMake 协同演化

头文件拆解直接暴露了反射生成器的若干隐蔽缺陷，本轮均通过修复生成器/元数据解决（严禁手改 `*.gen.*`）：
1. **输出契约版本化**：为 AHT 增加输出契约版本号（如 `empty-reflection-output-v3`、`script-binding-complete-types-v4`），确保输入头文件 hash 未变而生成器输出规则变化时自动触发正确重生成。
2. **Lua 条件包含与完整类型注入**：空反射头不再输出空 Lua 绑定块；当绑定签名包含 `ScriptEntity` 等前向声明引用时，AHT 仅在 `.gen.cpp` 的 Lua 模板实例化前注入完整头文件，避免在 `.h` 中造成循环包含。
3. **跨类型访问权限栈修复（Round 5 M2）**：AHT 原先使用文件级布尔 `access`，导致 `struct` 默认 `public` 与前序类状态串扰，拆分后在 42 个 `.gen.cpp` 的 6 个 `struct` 上暴露 `_is_public` 不一致；修复为按类/结构体维护访问栈并忽略注释与字面量。
4. **命名空间追踪器缺陷（`NamespaceTracker.h`）**：单行 `namespace A::B {` 会压入多层栈但单个 `}` 只弹出 1 层，导致前向声明块污染后续反射全名（如 `Ailu::Ailu::Render`）；通过将反射头内前向声明改回多行嵌套 `namespace A { namespace B {` 并以 `-force` 重建空缓存解决。

---

## 4. 关键头文件与模板热点指标变化精选

### 4.1 头文件解析开销（Inclusive 时间，单次观测，各条目间有重叠不可相加）

| 头文件 | 治理前 (s / TU) | 治理后 (s / TU) | 观测平台 | 主要治理手段 |
| --- | --- | --- | --- | --- |
| `Component.h` | 265.550 / 233 | **0 / 0** (内部零直接引用) | Machine A (`A2→A3`) | 拆为 13 个领域头 + `ComponentTypes.h` |
| `Physics2DComponents.h` | 115.325 / 110 | **4.752** (-95.88%) | Machine A (`A2→A3`) | 改用 `ComponentTypes.h` 脱离 `Component.h` |
| `Mesh.h` | 140.942 / 253 | **27.439 / 74** (-80.53%) | Machine A (`A2→A3`) | 10 span getter 外置 + `Component` 前向声明 |
| `AssetSystem.h` | 233.165 / 178 | **17.592 / 178** (-92.45%) | Machine A (`A0→A1`) | `AssetSystemImpl.h` PImpl + 值合同拆分 |
| `IParser.h` | 227.192 / 194 | **0.061 / 7** | Machine A (`A1→A2`) | `ImportSettings.h` 拆分 + 工厂外置 |
| `CpuPayload.h` | 17.892 / 429 | **1.969 / 414** (-89.00%) | Machine A (`A2→A3`) | 拆出 `CpuPayloadContext`（仅 2 路径包含） |
| `AssetDocument.h` | 44.493 / 70 | **0.475 / 1** (-98.93%) | Machine B (`B1→B2`) | 拆出 10 个 `*Documents.h`（`SceneDocuments` 7.739 s / 36 TU） |
| `Utils.h` | 37.975 / 535 | **0.120 / 3** (-99.68%) | Machine B (`B1→B2`) | 拆出 `StringUtils`/`StringConversion`/`ThreadName` |
| `Log.h` | 40.593 / 520 | **7.573 / 385** (-81.34%) | Machine B (`B1→B2`) | 拆出 `LogMessage`/`LogAppender` + `vformat` 外置 |
| `Serialize.h` | 34.913 / 415 | **3.898 / 311** (-88.83%) | Machine B (`B1→B2`) | 诊断与特化/对象遍历隔离 |
| `Transform.h` | 30.579 / 351 | **3.810 / 334** (-87.54%) | Machine B (`B1→B2`) | 清除旧 text `Archive` 残留操作符 |
| `DrawSubmission.h` | 12.273 / 162 | **0.494 / 129** (-95.97%) | Machine B (`B1→B2`) | 拆出 `DrawSubmissionRegistry.h`（仅 3 TU 使用） |
| `EditorApp.h` | 42.455 / 42 | **18.630 / 42** (-56.12%) | Machine B (`B1→B2`) | `Layer` 前向声明 + `JobGroup` |
| `Undo.h` | 20.761 / 30 | **1.926 / 31** (-90.73%) | Machine B (`B2→B3`) | 16 个普通函数体移入 `Undo.cpp` |
| `AssetEditor.h` (Engine) | 26.848 / 88 | **13.576 / 52** (-49.44%) | Machine B (`B2→B3`) | 拆出 `AssetEditSession.h` / `AssetLoadResultTypes.h` |
| `MSVC <future>` | 28.728 / 145 | **0.305 / 3** (-98.94%) | Machine B (`B3→B4`) | 纳入 `Engine` & `Editor` 私有 PCH |

### 4.2 高频模板与 STL 实例化消减代表项

- `<variant>`（Machine A, `A0→A1`）：`165.359 s / 700 pass → 0.329 s / 3 pass`（PCH 缓存）。
- `std::unordered_set<const void*>`（`CpuPayloadContext`, Machine A `A2→A3`）：`12.525 s / 429 TU → 0.034 s`（-99.73%）。
- `Type.h` 注册表 `unordered_map` 系列（Machine A `A2→A3`）：`function` map `8.916 → 0.016 s`（-99.82%），`Type*`/`Enum*` map 分别 `-99.83%` / `-99.82%`。
- `Texture.h` `RenderTexturePool` map/multimap（Machine A `A2→A3`）：`6.766 → 0.016 s`（-99.77%）与 `6.584 → 0.451 s`（-93.15%）。
- `CoreType.h` `unordered_map<String, u16>`（Machine A `A2→A3`）：`9.411 → 0.414 s`（-95.61%）。

---

## 5. 工程踩坑、退化原因与关键权衡

1. **文本包含图可达性 ≠ C++ 可编译性**：静态文本边界脚本忽略了 PCH、宏、隐式 `using` 与模板两阶段查找，导致 Round 1 与 Round 3 均在实编中暴露漏检（如 `Entity.h` 所需 `<ranges>`、`AssetDocument.h` 所需 `BlendSpaceSample`、`JsonArchive.h` 内联访问 `Type::GetProperties`、以及 `std::vector<GpuActivationUse>` 在头文件只需前向声明而 `sol2` `is_base_of` 在 `.gen.cpp` 必须完整类型）。**原则：任何边界收敛必须以真实 `build-debug` 编译链接通过为最低准入门槛。**
2. **命名空间合并与语义保真陷阱**：
   - `ALMath.hpp` 带有 `using namespace Math`，在 `VectorFormat` 中使用 `Ailu::Math::Detail` 会与序列化中的 `Ailu::Detail` 冲突（已改名为 `VectorFormatDetail`）。
   - Round 3 外置 `Shader`/`ComputeShader` 名称设置器时曾误改锁与所有权归属，在组件拆分轮次被发现并恢复原始锁定边界。
   - `Scope<T>` 若在头文件中自定义析构函数会隐式删除移动语义，必须在 `.cpp` 显式 `= default` 补回（`Undo.h`）。
3. **Round 3 墙钟反升 `+25.766 s` 的根因（Machine B `B2→B3`）**：尽管 Round 6 M1–M4 目标头文件耗时明显下降，但新增 `AssetDependency.gen.*` 触发 CMake `GLOB mismatch`，引发 `ZERO_CHECK`（+4.400 s）与 `AiluHeadTool.exe -force` 全量解析（+12.354 s），合计占去退化的 **65%**；其余来自当次编译/链接与后台波动（未改动的第三方库耗时同期上升 15%–26%）。同时印证 **Round 4 墙钟下降 31.243 s 中约 54%（-16.778 s）来自恢复干净的增量 codegen**，不能全部归功于 `<future>` PCH。
4. **累计耗时 ≠ 墙钟瓶颈**：`AssetSystem.cpp` 在多轮中都是累计耗时最高（或前二）的单 TU（如 49.235 s / 19.492 s），但它往往在编译批次早期即完成；真正决定批次结束时间的尾端 TU 是生成大量 `sol2` 绑定的 `ScriptUI.gen.cpp`（与 `VfxAsset.gen.cpp`），加上 `Engine` DLL 链接本身构成阻塞 `Editor` 编译的串行关口。
5. **PCH 的适用边界**：PCH 只缓存头文件文本/AST 解析，**无法消除普通模板在各 TU 的实例化开销**（如 `unordered_set<const void*>` 仍会在 444 个 TU 中各实例化一次）；且 PCH 具有最大失效半径，只能容纳高度稳定的标准库/系统头，不可放入 `Scene`、`Type`、`sol2` 等业务头。

---

## 6. 当前剩余瓶颈与后续演进方向（截至 Machine B Round 4）

截至 `session-04`（114.884 s），前端仍占 FE+BE 的 **85.97%**（1745.212 s），主要高价值切口如下：

1. **P1（直接影响墙钟）— `ScriptUI.gen.cpp` 批次尾端与 `sol2` 绑定集中度**：
   - `ScriptUI.gen.cpp`（13.868 s，WCTR 4.295 s，领先第二名 `ScriptEntity` 3.629 s 尾差）仍是 `Engine` 主批的绝对尾端。可评估通过 AHT 生成器分片或收敛非必要绑定来打平长尾（需同时核验 Lua 注册顺序与行为）。
2. **P1–P2 — `SerializeSpecializations.h` 开模板拉入 `JsonArchive.h`**：
   - `SerializeSpecializations.h`（141 TU，21.433 s）因开模板内部直接调用 `JsonArchive` `dynamic_cast` 与节点导航，仍把 `JsonArchive.h` 传播至 **180 个 TU（18.965 s）**。可将与 `T` 无关的 JSON 协议操作下沉为 `.cpp` helper。
3. **P2 — `Engine/Inc/Assets/AssetEditor.h` 结果合同收窄**：
   - 拆出 `AssetEditSession.h` 后，`AssetEditor.h` 仍解析 **52 TU / 11.220 s**，因其仍混杂操作/批处理结果类型与私有按值子系统。可进一步抽离纯结果结构。
4. **P3 — 核心公共值类型按值存储与工程串行调度**：
   - `Scene.h`（48.303 s / 133 TU）、`Type.h`（42.291 s / 281 TU，含 `Meta` `variant`-map 5.744 s）、`Shader.h`（35.046 s / 79 TU）、`JsonArchive.h`（递归 `variant` `_root`）与 `Vector4D<float>`（5.858 s / 576 TU）仍是主要累计热点；工程级 17 次 root `cl` 串行（95.043 s union）、`Engine` 链接门槛及 `AiluMath`/小库未开 `/MP` 也有进一步压缩空间。
5. **待补齐的验证缺口**：
   - 运行 Editor 并验收脚本/Lua 绑定、Undo/Redo、JSON 序列化、旧资产兼容、独立 `Player`/`Smoke`/`EditorTestHarness`（`EXCLUDE_FROM_ALL`）构建与测试，以及冷缓存/单头修改增量重编的专项对照实验。

---

## 7. 源码、诊断工具与原始采样产物索引

### 7.1 原始采样产物目录（`F:/AiluEngine/TestArtifacts/`）
- **Machine A (i7-8700)**：
  - A0 基线：`CompileDiagnosis-20261214`
  - 首轮实施/修复与 A1 复诊：`CompileP1P2-20261214`、`CompileRemainingHotspots-20261214`、`CompileDiagnosis-20261214-rerun-173254` / `rerun-2` / `rerun-3`（失败构建）→ `CompileDiagnosis-20261215-rerun-4`（通过）
  - Round 2 & A2 午间基线：`CppBuildDependency-20261215-01`、`CompileDiagnosis-20261215-current`
  - Round 3 / 组件拆分 & A3 优化对比：`CppBuildDependencyRound3-20261215`、`ComponentFamilySplit-20261215`、`CompileDiagnosis-20261215-optimized`
  - Render / UI & A4 Fresh 诊断：`RenderUiBuildDependencies-20261215-01`、`CompileDiagnosis-20261215-fresh-01`
- **Machine B (Ryzen 9 7950X)**：
  - B1 基线：`CompileDiagnosis-20261215-session-01`
  - Round 5 & B2 复采：`cpp-build-dependency-round5-20261215`、`CompileDiagnosis-20261215-session-02`
  - Round 6 M1–M4 & B3 复采：`CppBuildDependencyRound6_20261215`、`CompileDiagnosis-20261215-session-03`
  - Round 6 M5（`<future>` PCH）& B4 复采：`CppBuildDependencyRound6_20261215/M5`、`CompileDiagnosis-20261215-session-04`

### 7.2 诊断脚本、构建边界守卫与核心源码入口
- **诊断与静态边界工具（`Tools/BuildDiagnostics/`）**：`Capture-Compile.ps1`、`Analyze-Compile.ps1`、`Write-CompileSummary.py`、`Write-CompileArchitecture.py`、`Compare-Compile.py`、`Snapshot-CompileProjects.py`、`Check-HeaderBoundaries.py`、`HeaderBoundaryContracts.json`、`Check-ComponentFamilies.py`、`ComponentFamilyContracts.json`。
- **PCH 与代码生成**：`Engine/Inc/pch.h`、`Editor/Inc/EditorPch.h`、`AiluHeadTool/AiluHeadTool.cpp`、`AiluHeadTool/main.cpp`、`AiluHeadTool/NamespaceTracker.h`。
- **关键收敛模块**：
  - 核心/资产：`Engine/Inc/Framework/Common/{AssetSystem,Log,Utils,Allocator}.h`、`Engine/Src/Assets/AssetSystemImpl.h`、`Engine/Inc/Assets/{AssetHandle,AssetRef,AssetDependency,AssetEditSession,AssetLoadResultTypes,AssetDocumentHeader}.h`、`Engine/Inc/Assets/Documents/*Documents.h`
  - 反射/序列化：`Engine/Inc/Objects/{Type,Serialize,SerializeObject,SerializeSpecializations,JsonArchive,Object}.h`、`Editor/Inc/Common/Undo.h`、`Editor/Src/Common/Undo.cpp`
  - 场景/组件/脚本：`Engine/Inc/Scene/{Scene,Entity,EntityTypes,SceneStreamingTypes,ComponentTypes}.h`、`Engine/Inc/Scene/Components/*Components.h`、`Engine/Inc/Framework/Script/{ScriptSystem,ScriptSystemLua}.h`、`Engine/Src/Framework/Script/ScriptSystemImpl.h`
  - 渲染/RHI/UI：`Engine/Inc/RHI/Types/{Binding,PipelineDesc,VertexInputLayout}.h`、`Engine/Inc/RHI/DX12/{D3DContext,D3DFormat}.h`、`Engine/Inc/Render/{Shader,Material,Texture,TextureTypes,Buffer,BufferDataTypes,GpuResource,GpuHandle,GpuResourceRegistry,CoreType,ShaderBindingLayout,PsoRuntimeTypes,CommandRecordingContext,RenderFrameContext,RenderGraph,DrawSubmission,DrawSubmissionRegistry,BVHNode,CullingTypes,FrameResourceConstants}.h`、`Engine/Inc/UI/{Basic,UIStyleBasic,UIRenderer,UIElement,UISlot}.h`、`Editor/Inc/Inspector/ComponentEditorHelpers.h`、`Editor/Src/Inspector/ComponentEditorHelpers.cpp`
