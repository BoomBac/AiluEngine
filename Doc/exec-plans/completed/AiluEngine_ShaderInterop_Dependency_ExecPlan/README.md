# AiluEngine — ShaderInterop C++ Dependency Narrowing ExecPlan

> 源码基线：用户上传的 `AiluEngine_Source(20261119-162723).zip`，仅包含 `Engine/` 与 `Editor/` 源码快照；**不是**先前 GitHub `master` 的替代假设。以此 ZIP 为当前决策依据，执行时仍需在实际工作树复核。  
> 计划规模评估：**中等、跨 Render/RHI/Editor 编译边界**，建议分 Milestone 执行；本文档采用短 README + progress + 5 个独立阶段文件，**不要求对引擎源码做同样的文件拆分**。  
> 源码新增文件预算：**明确只新增 1 个** `ShaderFeatureInterop.h`；除此之外不新增/拆分源码文件。先解决 C++ 公共头扇出，再将已有 Feature ABI 类型迁移到这个单一新头。

## Purpose

在尽可能少新增/拆分源码文件的前提下，减少 `Engine/Inc/Render/ShaderInterop.h` 对 C++ 翻译单元的传递包含，缩小后续增加 GPU 共享结构体时的增量重编译范围。保留 `ShaderInterop.h` 作为稳定的核心 CPU/HLSL ABI，新增一个 `ShaderFeatureInterop.h` 存放功能特定的 CPU/HLSL 共享结构；不采用代码生成或“一效果一个文件”的系统性拆分。

## Scope

- 审计并精简 `RenderConstants.h`、`Buffer.h`、`StaticDiffuseProbeSystem.h` 等公共头的依赖；按需使用前置声明与 `.cpp` 明确 Include。
- 清除有证据支持的废弃常量/死声明，避免为了保留冗余 `sizeof` 别名而新增头。
- 处理 `CommonPasses.h` 的一次性 Camera CBuffer CPU 缓存；评估 `Mesh.h`、`Renderer.h` 等广泛被包含头的完整类型需求。
- 保留确有按值成员的头文件 Include（例如 `GfxCommand.h`、`RenderPipeline.h`、`MiscPasses.h`、`SceneRayTracingProxy.h`），不强求零依赖。
- 建立可复现的静态 Include 影响范围统计和 MSVC 实际增量编译验证。
- 新增一个 Feature ABI 头，并按实际使用点搬迁 GI、Static Probe、RT 相关共享数据；修正 HLSL Include、Shader Artifact 依赖和打包拷贝。

## Non-goals

- 不修改 GPU 结构体字段、顺序、对齐、寄存器槽和二进制 ABI；为了精确引用新 Feature 头，**允许调整 HLSL Include 及 Shader Cook/Player 的头文件 staging**，但不得改变语义/变体策略/Artifact Key 算法。
- 不重构 Buffer/RHI 抽象，不引入统一 GPU Schema/代码生成器；不重做所有 RenderConstants。
- 不在本计划内实现 Material/Primitive/Probe 动态扩容，也不修改阴影容量策略；发现问题只记入 Known Follow-ups。
- 不为了减少统计数字而引入额外堆分配、复制、指针失效、跨 DLL ABI 风险，或改变资源生命周期。

## Architecture Constraints

1. **完整定义规则**：按值成员、`sizeof(T)`、数组元素存储、成员访问必须有完整定义；纯指针/引用/函数声明可尝试前置声明。`Vector<T>` 为 `std::vector<T>` 别名，虽支持部分不完整类型用途，内联 `size()`、`std::span` 转换、析构、默认移动操作可能触发完整类型要求。
2. **每个 GPU ABI 类型只有一个定义**：`ShaderInterop.h` 维护稳定核心数据；`ShaderFeatureInterop.h` 维护真实 CPU/HLSL 共享的效果数据，按原字段原样迁移。光源数组数量仍是 Shader 布局契约；不要在 C++ 与 HLSL 复制未经验证的 magic number。
3. **已有公共头自足**：去除间接 Includes 后，每个头必须能通过独立包含编译；`.cpp` 使用 GPU 数据时显式包含 `Render/ShaderInterop.h`。
4. **恰好一个新源码头**：`ShaderFeatureInterop.h` 只能依赖基础 `ShaderInterop.h`，不能反向依赖；禁止通过 `RenderConstants.h`/`Buffer.h`/`common.hlsli`/`cbuffer.hlsli` 全局传播。必须保留按值 ABI 数据的头可以直接显式 Include 所需头，不为“完美解耦”新造其他文件。
5. **不改变功能/性能语义**：Camera/Object/Scene 缓冲区的字节数不变；Shadow、Reverse-Z、MSVC/Editor/Runtime 行为不变。
6. 每个 Milestone 独立构建验收，未通过不得推进下一阶段；保留原有工作树脏改动，最小差异，不顺带格式化其他代码。
7. 新增/改动代码遵循项目约定：小写+下划线变量、`_` 前缀成员、静态以 `s` 开头，常量 `k` 小驼峰，类/函数驼峰；尽量保持每行不超过 160 列。

## Baseline

### 上传快照的可复核静态扫描

扫描 `Engine/` 与 `Editor/` 的 C++ Include 图（递归解析实际存在的本地头，**未按预处理宏做精确分支解析**）：

| 指标 | 基线 |
|---|---:|
| `.cpp` 文件 | 555 |
| 可能传递依赖 `ShaderInterop.h` 的 `.cpp` | **363**（Engine 230 / Editor 133） |
| 直接包含 ShaderInterop 的源码/头 | **8**（其中 4 个 `.h`、4 个 `.cpp`） |
| `Buffer.h` 的潜在 `.cpp` 受影响面 | 331 |
| `RenderConstants.h` 的潜在 `.cpp` 受影响面 | 363 |
| 仅在图上移除 `Buffer.h -> ShaderInterop.h` | **仍为 363** |
| 再移除 `RenderConstants.h -> ShaderInterop.h` | **约 120** |
| 再移除 `StaticDiffuseProbeSystem.h -> ShaderInterop.h` | **约 15**，**未补回必须的 Include**，不是可运行结果 |

以上数字仅说明**高扇出根因**，并非 MSVC 实际重编文件数量、也不是改造后的最终目标值。实际补回 `GfxCommand.h`、`RenderPipeline.h` 等合法完整类型依赖后，会回升。最小模拟补回这些必要入口约为 107，但其他真实编译依赖可能提高结果，**不得把 107 当成保证**。

### 已确认的代码事实

- `Buffer.h` 中仅 `PrimitiveIndirectDrawArguments` 需要 `CBufferPrimitiveDrawData`；在此 ZIP 内全局仅找到该结构体声明，无调用。
- `RenderConstants.h` 中 `kPerMaterialDataSize`、`kMaxPassDataCount` 只参与 `kPerFrameTotalSize`，后者在源码中未找到使用；`kPerObjectDataSize / kPerCameraDataSize / kPerSceneDataSize` 是 `sizeof` 别名。
- `CommonPasses.h` 的 `CubeMapGenPass::_camera_data[6]` 在 `CommonPasses.cpp` 中仅初始化、立即拷贝到对应 `_per_camera_cb[i]`，此后读取的是 ConstantBuffer。
- `Mesh.h` 存储 `Vector<TriangleData>`，而内联 `GetTriangleData()` 返回 `std::span`；直接前置声明 `TriangleData` 会遇到不完整类型下 `vector::size()`/span 转换问题，必须改为 `.cpp` 实现并验证移动操作。
- `Renderer.h` 含多组 `Vector<GPUData>`，析构在 `.cpp`；可尝试前置声明，但不能未经 MSVC 实测就断言可行。
- `GfxCommand.h` 的 `CommandDraw`、`RenderPipeline.h` 的 `ViewEntity`、`MiscPasses.h` 的 `VolumeTexturePreviewPass`、`SceneRayTracingProxy.h` 的 `UnifiedLightBufferConfig` 有按值 ABI 数据；必须保留完整定义或改变实现（默认保留）。

## Target Outcome

- `Buffer.h`、`RenderConstants.h`、`StaticDiffuseProbeSystem.h` **不再直接或通过新引入的头**依赖完整 `ShaderInterop.h`；`CommonPasses.h` 不再为仅初始化一次的数据缓存依赖完整 Camera ABI。
- 保证 GPU ABI 的**字段、顺序、大小、对齐及上传二进制不变**；允许 `ShaderInterop.h` 减少效果结构体定义并将这些定义原样移到 `ShaderFeatureInterop.h`，目标**仅新增 1 个源码头**。
- 基于同口径静态分析，受影响 `.cpp` **较基线至少下降 50%**（目标 ≤180；尝试逼近 100–150）。若达不到必须分析保留的高扇出边，并在阶段内继续修正或明确将该阶段标记未通过。
- MSVC Engine + Editor 完整构建无错误，局部使用场景回归通过；实际增量编译数量在相同配置下明显下降，提供日志与计数而不是只凭静态扫描判定。

## Relevant Files

| 层级 | 关键文件/作用 |
|---|---|
| ABI 真值 | `Engine/Inc/Render/ShaderInterop.h`（Core）及新建的 `ShaderFeatureInterop.h`（Feature） |
| 主要依赖根 | `Engine/Inc/Render/{RenderConstants.h,Buffer.h}` |
| 条件可瘦身的头 | `Engine/Inc/Render/{StaticDiffuseProbeSystem.h,Mesh.h,Renderer.h,RenderingData.h,CommandBuffer.h}` |
| 短期临时数据 | `Engine/Inc/Render/Features/CommonPasses.h` 与 `Engine/Src/Render/Features/CommonPasses.cpp` |
| 必须完整类型 | `Engine/Inc/Render/{GfxCommand.h,RenderPipeline.h,Features/MiscPasses.h,RayTracing/SceneRayTracingProxy.h}` |
| 常量使用点 | `Engine/Src/{Render/FrameResource.cpp,Render/RenderPipeline.cpp,Render/Renderer.cpp,Render/ShadowSystem.cpp,Render/CommandBuffer.cpp,UI/*.cpp,...}` |
| 编译验证 | 当前 ZIP 未提供顶层构建配置、CI 与完整第三方依赖；在真实引擎工作树执行 CMake/MSVC Debug/Release 构建 |

## Milestones

| 阶段 | 工作 | 独立验收 |
|---|---|---|
| **M0** | 复测基线、确认构建入口和 Include 测量方法 | 基线与可复现脚本/构建日志就绪 |
| **M1** | 删除死声明/冗余尺寸与总容量常量，局部显式 `sizeof`，让 Buffer 先脱离 ABI | Engine + Editor 构建通过；`Buffer.h` 不再包含 ShaderInterop |
| **M2** | `RenderConstants.h` 脱离 ABI、修复显式 Include、前置声明及内联完整类型使用；处理 CommonPasses/Mesh | Engine + Editor 构建通过；关键公共头自包含；无 ABI 改变 |
| **M3** | 仅新增 `ShaderFeatureInterop.h`，迁移 GI/Probe/RT 的跨语言共享结构体，修改必要局部 Shader Include 和包拷贝 | 1 个新头；CPU/GPU ABI 完全不变；HLSL、Cook、Player 编译通过 |
| **M4** | 真实重编计数、功能/ABI 回归、清理残余依赖，输出量化结果 | 满足受影响面目标且真实增量构建改善；关键用例通过 |

具体操作见 `m0-baseline.md`、`m1-root-pruning.md`、`m2-include-hygiene.md`、`m3-feature-interop.md`、`m4-validation.md`。

## Current Milestone

**M4 已完成：PASS_WITH_USER_WAIVERS**。最终静态影响面 119/555；Core 头实测触发 122 个 Engine/Editor 对象，Feature 头触发 14 个；Shader Cook、ABI reflection/cache、Cubemap、ToneMapping、SunVisibility GPU 与 Debug 构建通过。M1 两项 smoke 测试夹具已修正并通过重测；M3 Player runtime 与实际 `package_player` gate 按用户放行记录，不视为 PASS。

## Progress

- [x] 读取本次上传 ZIP 并识别关键直接 Include、传递链和冗余常量。
- [x] 得到初步静态扇出统计及必要完整定义的例外清单。
- [x] M0 基线测量通过：555 个参与口径 `.cpp`；静态可达 361；MSVC 时间戳探针实际重编 Engine/Editor 363 个对象，日志归档于任务专属 TestArtifacts 目录。
- [x] M1 通过用户豁免（GPU smoke 失败项保留记录，见 `m1-root-pruning.md`）。
- [x] M2 通过：静态影响面 119/555；实际 Engine/Editor 重编 122 个对象；零新增头文件。
- [x] M3 PASS_WITH_USER_WAIVERS：DXC reflection 验证 6 种 Feature record 的成员布局与 C++ 一致；Player runtime capture 与实际 `package_player` target 经用户放行。
- [ ] M4 通过。

## Decision Log

1. **先减 C++ 依赖，再集中管理 Feature ABI**：M1–M2 不动核心 ABI；M3 仅搬迁既有 Feature 数据并补 Shader/打包的局部 Include。
2. **不造尺寸头**：CBuffer 数据大小由拥有完整结构定义的 `.cpp` 使用 `sizeof(T)`，删除重复别名。
3. **接受必要按值头的直连**：不能为了全局“零 Include”而改变 ABI、内存布局或引入新对象生命周期。
4. **不顺便重做容量策略**：不因编译优化修改材质/Primitive/Probe 分配策略。
5. **M3 验收边界**：GPU ABI stride/reflection 必须验证；用户明确放行 Player runtime capture 与实际 `package_player` target。隔离 package staging/Cook 仍实际执行并通过。

## Surprises & Discoveries

- 对 `Buffer.h` 单独去依赖，静态扇出不下降，因为 `RenderConstants.h` 仍覆盖同一批编译单元；两者必须配套治理。
- `CommonPasses.h` 内保存的 `CubeMapGenPass::_camera_data[6]` 可以局部化，是不拆新文件的高收益切入点。
- `Mesh.h` 虽然只有 `Vector<TriangleData>`，但内联 span accessor 不能只前置声明。
- 当前 `ViewEntity::PushRenderNode()` 使用 `% kMaxRenderObjectCount` 写入，但计数继续递增，可能出现逻辑/排序范围异常；不作为本次解耦的阻塞项，另列 Follow-up。
- 此次上传源码与先前线上仓库快照部分功能实现不同，例如 SurfelGI 文件规模有明显差异；执行时**不得引用旧快照的结论来代替本 ZIP 结果**。

## Validation

各 M 文件均规定构建与测试检查。最终必须在**实际可编译仓库**运行，不能把源码静态扫描当作编译通过。重点对比修改 ShaderInterop 后的受影响 `.cpp`、完整头自包含、Engine/Editor Debug/Release、Camera/Shadow/Material/Scene/RenderGraph/RT/Probe 关键路径。

## Known Follow-ups

- `ViewEntity::_render_nodes` 固定 2000 容量及 `%` 溢出行为需独立修复。
- `kMaxMaterialDataCount`、`kMaxScenePrimitiveCount`、Static Probe 固定容量的动态扩容策略，另立项目。
- `ShaderInterop.h` 中 CBuffer scalar-array padding 的 HLSL/C++ 打包一致性应另做 ABI 反射测试；**本计划不得私自修改布局**。
- 若优化后剩余扇出长期仍高，可以在有收益证明后单独评估小型 ABI 轻量头或模块化，但不是本计划的默认步骤。

## Blockers

M3 已在完整工作树验证。M4 按 `m4-validation.md` 继续；M3 被用户放行的运行/target 项记录为未执行，不作为 PASS。

## Next Step

M4 已完成。M1 ToneMapping/SunVisibility smoke 夹具问题已修正并通过；M3 用户放行项仍不计作 PASS。

## Outcomes

M0、M1、M2、M3（Player runtime capture、实际 package_player target 豁免）和 M4 完成。量化结果、日志与 GPU 回归结果见 `progress.md` 和 `m4-validation.md`；用户放行的运行/target 项不作为 PASS。

## Resume Protocol

1. 先读 `README.md` 与 `progress.md`，仅打开 `Current Milestone` 对应 `mX-*.md`。
2. 核对真实工作树是否等于 `20261119-162723` 快照；如有差异先更新 Baseline 与 Decision Log。
3. 执行当前阶段、记录变更文件/计数/验证/意外，**验收通过才修改 Current Milestone**。
4. 保留无关变更；失败时修正当前阶段或回退本阶段修改，不能跳过 Build Gate。
