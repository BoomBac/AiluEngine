# M2 — Eliminate High-Fanout Transitive Includes

## Purpose

在 M1 通过基础上，从 `RenderConstants.h` 等高扇出公共头解除 ShaderInterop 依赖；通过前置声明/移出内联和极小的 `.cpp` 局部化来修复真正需要完整定义的地方，**M3 才迁移部分 Feature 类型；本阶段不拆分 ShaderInterop 本体**。

## Scope / Implementation

按顺序分小提交实施，每次修复当前编译错误而非补回到高扇出入口。

### 1. `RenderConstants.h` —— 首要门槛

- 删除 `#include "ShaderInterop.h"`，保持 `RenderConstants.h` 自包含，不能让 `CoreType.h`、`PipelineState.h`、`Texture.h` 等继续间接获得 ShaderInterop。
- 去掉 C++ 的 `kMaxDirectionalLightNum / kMaxPointLightNum / kMaxSpotLightNum / kMaxAreaLightNum` 这些 Shader 数组容量别名。持有 `CBufferPerSceneData` 的 `Renderer.cpp` / `VolumetricFog.cpp` 优先从相应数组直接获取容量（例如 `std::size(scene_data->_PointLights)`），这样只有实际使用者需要 ABI 完整类型。
- `ShadowSystem.cpp` 等只做数量约束的实现文件，直接 `#include "Render/ShaderInterop.h"` 并引用共享 ABI 上限，或通过其已有实参/数组计算容量；不用 RenderConstants 间接提供。
- `RenderConstants::kMaxCascadeShadowMapSplitNum` **不能随意删除**：`ShadowSystem.h` 的 `Array<Vector4f, ...>` 依赖编译期常量。M2 阶段零新增文件优先解法：将其改成独立的 CPU 阴影预算值 `4u`（保留原名称可减小改动），并在包含 `ShaderInterop.h` 的 `.cpp` 增加 `static_assert`，校验它不超过/符合 Shader 的 `kMaxCascadeShadowMapSplit`。该数值是独立 CPU 资源预算，不假装完全无重复；如后续可证明必须严格单源，优先复用 M3 的单一 Feature 头或在现有 ShaderInterop 内调整；本阶段不新增其他轻量头。
- `kZFar / kZNear` 目前也由 ShaderInterop 定义；检查 `Camera.cpp`、`CommandBuffer.cpp`、`CommonPasses.cpp`、`PostprocessStack.cpp`、Pick 等源文件：需要时在 `.cpp` 直接包含 ABI 头，**不改变 Reverse-Z 行为**。
- `RenderConstants.h` 中与 ShaderInterop 无关的帧数、RT 数、资源预算常量本阶段保留；不进行动态容量重构。

### 2. `CommonPasses.h` —— 高收益但无需新头

- 删除 `CubeMapGenPass::_camera_data[6]`（C++ 类的布局改变，需重编涉及该类的客户端，但 GPU ABI 不变）。
- 在 `CommonPasses.cpp` 初始化 6 个 cubemap face 的循环内用局部 `CBufferPerCameraData camera_data{}` 填充，然后立即复制到 `_per_camera_cb[i]`；该成员在当前上传源码其余位置没有后续读取，生命周期可以缩短。确保每个 face 的预曝光、矩阵、CB 数据一致。
- `CommonPasses.h` 不再依赖完整 Camera CBuffer；使用完整定义的 `.cpp` 自己直接 Include ShaderInterop。

### 3. `StaticDiffuseProbeSystem.h` / `RenderingData.h` / `CommandBuffer.h`

- `StaticDiffuseProbeSystem.h`：将 `StaticDiffuseProbeGroupData`、`StaticDiffuseProbeSHData` 改为在 `Ailu::Render` 中前置声明，移除 ShaderInterop Include，`StaticDiffuseProbeSystem.cpp` 明确 Include。
- `RenderingData.h`：只有 `Vector<PrimitiveData>*`、`Vector<MaterialData>*` 等指针，使用前置声明；需要操作元素的 `.cpp` Include ABI 头。
- `CommandBuffer.h`：`CBufferPrimitiveDrawData`、`CBufferPerObjectData` 只出现在参数 `const &`，可前置声明；`CommandBuffer.cpp` 直接 Include。
- 每个改动都测试头独立包含，不能利用 PCH 把未声明类型掩盖。

### 4. `Mesh.h` —— 不完整类型的关键陷阱

- `Mesh` 持有 `Vector<TriangleData>`，且构造/析构在 `.cpp`，允许尝试在头中前置声明 `TriangleData`，**前提是避免在头内实例化要求完整类型的操作**。
- 当前 `GetTriangleData()` 在头内执行 `return _triangle_data;`，会触发 vector→span 的 size 计算；改成 **在 `Mesh.h` 只声明、在 `Mesh.cpp` 定义**，再移除对 `TriangleData` 的传递依赖。
- `Mesh(Mesh&&) noexcept = default`、move assignment 的头内默认实现与其他内联方法也须在 MSVC 上检查；若要求完整类型，移出到 `.cpp`，不要为了减少 Include 引入额外指针/分配。
- `Mesh.cpp` 显式 Include ShaderInterop；`MeshArtifact.h` 若在消费端需要完整 `TriangleData`（尤其默认析构的 `Vector<TriangleData>`）可以直接包含 ABI 头，允许小范围真实依赖。
- **此项很关键**：只在模拟图中给 `Mesh.h` 恢复 ABI Include，潜在受影响文件就从约 107 回升到约 286；如不能前置声明，优先消除完整类型障碍，而不是放弃这项优化。

### 5. `Renderer.h` —— 有条件执行

- 当前有多个 `Vector<PrimitiveData>`、`Vector<PrimitiveGIData>`、`Vector<MaterialData>`、`Vector<StaticDiffuseProbe...>`、`Vector<ShaderArealLightData>` 成员；析构在 `.cpp`。尝试前置声明并将完整类型使用留在 `Renderer.cpp`。
- MSVC C++20 要求检查所有内联函数、隐式生成特殊成员函数、导出类/标准容器实例化。若实际导致编译或对象语义复杂化，**保留当前必要 Include 并记录受影响范围**，不为省编译牺牲类型完整性。

### 6. 接受必要的完整类型边界

- `GfxCommand.h`: `CommandDraw::_primitive_draw_data` 为按值 `CBufferPrimitiveDrawData`；在这里直接显式 Include `Render/ShaderInterop.h`（或在已经证明安全的现有完整定义路径中声明），不要再借 `RenderConstants.h` 偷渡。
- `RenderPipeline.h`: `ViewEntity::_camera_data` 按值保存；默认允许直接 Include ABI，不为了降编译范围改成间接分配。
- `MiscPasses.h`: `VolumeTexturePreviewPass::_per_camera_cbuf` 按值保存，同理。
- `RayTracing/SceneRayTracingProxy.h`: `UnifiedLightBufferConfig` 按值且内联访问 `_light_count`，保留直接 Include。
- 对各 `.cpp` 中 `CBuffer*`、`Primitive*`、`TriangleData`、`LBVHNode`、`kZFar/kZNear`、宏/枚举使用点实施 IWYU（Include What You Use），包括 Engine/Editor 的 AssetPreview、Pick、UI、FrameResource 等；优先修 `.cpp`，不要修回 `Buffer.h`、`RenderConstants.h`。

## Non-goals

本阶段暂不改 `ShaderInterop.h` 实际内容、不重新组织 HLSL；M3 再迁移 Feature 结构体；不过度重构 Mesh/Renderer 类所有权、不改结构体布局与 GPU 数据字节。

## Architecture Constraints

M2 阶段 0 个新源码头，M3 按新版计划另新增且仅新增一个 Feature 头。所有必要完整类型依赖都必须被真实保留。更改 `CubeMapGenPass` CPU 对象尺寸可接受，但必须完整重建 Engine/Editor 并验证 cubemap 生成行为；不改变 GPU 输出的 CB 字节。

## Baseline

上传 ZIP 静态扇出 363/555；仅去掉 Buffer/RenderConstants 后约 120；静态模型中补回 `GfxCommand.h`、`RenderPipeline.h`、`MiscPasses.h` 完整定义边，约 107；若 `Mesh.h` 不能脱离，又回升到约 286。以上是设计判断用的**模拟**，不是最终编译数字。

## Target Outcome

`RenderConstants.h`、`Buffer.h`、`StaticDiffuseProbeSystem.h` 与 `CommonPasses.h` 不经自身路径传播整个 ShaderInterop；Mesh 通过前置声明缩小传播；Engine + Editor Debug 编译完整通过。

## Relevant Files

`Engine/Inc/Render/{RenderConstants.h,Buffer.h,StaticDiffuseProbeSystem.h,RenderingData.h,CommandBuffer.h,Mesh.h,Renderer.h,RenderPipeline.h,GfxCommand.h,ShadowSystem.h}`、`Features/{CommonPasses.h,MiscPasses.h}`、对应 `.cpp` 与 `Editor/Src` 实际调用处。

## Milestones

M2 逐步骤构建检查；满足所有 Acceptance Criteria 才进入 M3。

## Acceptance Criteria

- [x] `RenderConstants.h`、`Buffer.h`、`StaticDiffuseProbeSystem.h` 不 Include 完整 ShaderInterop，且头独立编译通过。
- [x] `CommonPasses.h` 不再存储仅一次性使用的 `_camera_data[6]`；六面 cubemap GPU 验证通过。
- [x] `Mesh.h` 的 `TriangleData` 依赖收窄并通过 MSVC。`MeshArtifact.h` 按值保存 `Vector<TriangleData>`，无完整定义时 MSVC 报 C2036；已评估移动 artifact 生命周期/容器不合适，保留该消费头的直接 ABI Include，并复测影响面为 119/555。
- [x] Renderer/RenderingData/CommandBuffer 的不完整类型声明通过 MSVC Debug 和无 PCH 编译检查。
- [x] M2 未修改 `ShaderInterop.h`、Shader 资源或 GPU ABI；CPU Cubemap pass 成员已局部化，GPU CB 字节不变。
- [x] Engine + Editor Debug 编译通过；14 个关键头在默认与 `/D_REVERSED_Z` 两种配置下独立、无 PCH 编译通过。

## Validation

| 验证 | 结果 |
|---|---|
| Engine + Editor Debug | PASS：`cmake --build --preset build-debug -- /v:minimal`，含 Plugins 和默认 Test targets；恢复时间戳后的 warm build exit 0。 |
| 独立头自包含 | PASS：14 个 Render 关键头分别用 MSVC `/Zs`、不使用 PCH 编译；`/D_REVERSED_Z` 配置下同 14 个头再次通过。日志位于 `F:\AiluEngine\TestArtifacts\ShaderInterop-M2-20261120\headers_no_pch.log` 与 `headers_reverse_z_no_pch.log`。 |
| Cubemap GPU 验证 | PASS：`RhiValidation --case SKY-CUBEMAP`，exit 0，D3D12 errors=0；结果 `F:\AiluEngine\TestArtifacts\ShaderInterop-M2-20261120\SkyCubemap\result.json`。 |
| 静态 Include 图 | 119/555（Engine 83、Editor 36），同 M0 静态基线 361/555，下降 67%。保留 5 个必要 ABI 头和 26 个直接使用 ABI 的 `.cpp` Include 边。 |
| MSVC ShaderInterop 时间戳探针 | PASS：Engine 84、Editor 38、Plugins 1、Test 1，共 124 个新写入对象；日志 `F:\AiluEngine\TestArtifacts\ShaderInterop-M2-20261120\shaderinterop_incremental_build.log`。M0 Engine+Editor 为 363，当前为 122，下降 66%。 |
| MSVC RenderConstants 时间戳探针 | PASS：Engine 230、Editor 133，共 363 个对象，日志 `renderconstants_incremental_build.log`。RenderConstants 仍是高扇出常量头；本计划的核心 ABI 增量门槛以 ShaderInterop 探针衡量。 |

更改文件清单由本阶段 git diff 提供；未触及 `ShaderInterop.h`，新增源码头数量为 0。M3 才进行单一 Feature ABI 头迁移。

## Current Milestone

M2（通过）。

## Progress

- [x] RenderConstants/Buffer/StaticProbe/CommonPasses 高扇出依赖已解开。
- [x] Renderer/RenderingData/CommandBuffer 前置声明与 Mesh TriangleData 窄化已通过 MSVC。
- [x] Debug build、默认与 Reverse-Z 无 PCH header checks、cubemap GPU 验证通过。
- [x] 静态影响面 119/555；真实 ShaderInterop 增量 Engine/Editor 重编 122 个对象。

## Decision Log

保留本阶段的“先收窄 Include，再迁移 Feature 数据”原则。

RenderConstants 的四个共享 light 数组容量别名删除；真实使用点优先用 CBuffer 数组长度，阴影实现直接引用 ShaderInterop 上限。Cascade CPU 固定存储保留 `kMaxCascadeShadowMapSplitNum = 4`，ShadowSystem.cpp 用静态断言确保与 Shader 上限相等。

## Surprises & Discoveries

Feature 结构体将在 M3 转移，M2 不应预先添加 Feature 全局 Include。

- 切断 ShaderInterop 传递 Include 后，`CoreType.h` 和 `GpuResource.h` 自身暴露了此前由数学/容器头间接提供的类型；分别补上 ALMath 和 Vector 的所有权 Include。
- `Mesh.h` 的 forward declaration 可以通过 MSVC；真正要求完整 TriangleData 的是 `MeshArtifact.h` 内部 `Vector<TriangleData>` copy assignment（C2036），因此只在该消费头保留 ShaderInterop。
- 用户已豁免的 M1 ToneMapping/SunVisibility smoke 失败项继续保留在 M4；M2 Cubemap 专项 GPU smoke 通过。

## Known Follow-ups

M3 单头 Feature ABI 迁移与 Shader/打包兼容；M1 ToneMapping/SunVisibility GPU smoke 失败项仍待 M4 基线复核。

## Outcomes

M2 PASS。ShaderInterop 传递影响面从 M0 的静态 361/555、实际 363 Engine/Editor 对象降至静态 119/555、实际 122 对象。M3 可开始；0 个新源码头，ShaderInterop 与 GPU ABI 未改。

## Resume Protocol

当前阶段有编译错误时只补实际需要的 Include；不可把 ShaderInterop 加回 RenderConstants/Buffer 来“快速修复”。不能通过则停留 M2。
