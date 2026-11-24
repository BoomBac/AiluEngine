# M3 — One Feature-Specific CPU/HLSL Interop Header

## Purpose

在 M0–M2 缩小 C++ 传递依赖后，仅新增**一个** `Engine/Inc/Render/ShaderFeatureInterop.h`，从 `ShaderInterop.h` 迁出变化较频繁、并非全局渲染协议所必需的 Feature GPU 数据结构，使未来新增 GI、Probe、Ray Tracing 等效果结构体时，不再编辑全局 ABI 头。重点保持所有字段和 GPU ABI 完全一致。

## Scope

1. 新增且仅新增一个 C++/HLSL 共用头：`Engine/Inc/Render/ShaderFeatureInterop.h`。保留原始 `ShaderInterop.h` 作为基础 Camera/Scene/Object/Primitive/Material 的稳定定义来源，**禁止**在原始 `ShaderInterop.h`、`RenderConstants.h`、`Buffer.h`、`common.hlsli` 或 `cbuffer.hlsli` 中自动 Include Feature 头。
2. 优先按实际消费边迁移以下**6 个已有类型**，每组完成后独立编译和 shader 验证：
   - Static GI：`PrimitiveGIData`、`StaticDiffuseProbeGroupData`、`StaticDiffuseProbeSHData`；
   - Ray/Path Tracing：`UnifiedLightData`、`UnifiedLightBufferConfig`、`UnifiedLightSamplingData`。
3. 仅在真实使用点显式引入 Feature 头。核心结构 `PrimitiveData` 虽有 `_gi_data_index`，它属于通用 Primitive ABI，**本计划不移动、不删字段、不改含义**。`ShaderArealLightData` 同时服务 raster lighting，默认继续留在基础头；若以后真的高频修改再单独评估。
4. `ShaderFeatureInterop.h` 可 **单向** `#include "ShaderInterop.h"`，复用现有 CPU/HLSL 类型映射与命名空间约定。不得让基础头反向包含 Feature；不要增加第二个类型映射基础头来追求形式上的“完全独立”。
5. `StaticDiffuseProbeSystem.h` 只在接口声明中出现 `Vector<...>&`，维持前置声明，在 `.cpp` 引入 Feature。`Renderer.h` 现有 `Vector<T>` 成员优先采用 M2 验证通过的不完整类型方案，不能因为迁移把 Feature 头重新扩散到公共入口；按值成员如 `SceneRayTracingProxy.h::_unified_light_config_cpu` 允许显式完整 Include。
6. HLSL 在**实际消费** `PrimitiveGIData` / Static Probe / Unified Light 的局部 `.hlsli` 中包含 Feature 头，严格核对 `#if AL_PACKAGE_SHADER_INTEROP` 和源码树相对路径。重点查验：`primitive.hlsli`、`static_diffuse_probe.hlsli`、`ray_trace/gpu_scene.hlsli`、`ray_trace/rt_common.hlsli`、`ray_trace/PathTrace/*`。`primitive.hlsli` 目前直接使用 `PrimitiveGIData`，这意味着 Feature 头的部分改动仍会波及引用 Primitive 的 Shader：**承认这一剩余耦合，暂不再拆小文件**。
7. `AL_UNIFIED_LIGHT_TYPE_*` 与 `AL_UNIFIED_LIGHT_FLAG_*` 宏是否迁移，以完整消费列表为准，确保 HLSL/C++ 没有断裂；如涉及当前未迁移的核心逻辑，可暂留基础头并记录理由。**只允许单处定义，不复制两份**。
8. 把 Feature 头加入已有的 Shader 资源打包和 Player staging 流程：`PackageManifest.cpp` 当前仅显式复制 `Inc/Render/ShaderInterop.h`，须同步复制新头；复查实际工作树的 `Player/CMakeLists.txt` 等拷贝脚本（本 ZIP 未包含顶层 Player 文件）；保持独立源码、Cook、严格打包模式三条路径可用。
9. 确认 Shader Artifact `_dependencies` 记录新头，修改新头后依赖它的 Variant 判定失效，而普通不包含 Feature 头的 Variant 仍可命中缓存。不要靠全局版本号一刀切失效。

## Non-goals

不再新增 `GpuTypes.h` 等基础文件；不使用 Schema/代码生成；不拆成每个 Feature 一份头；不移动基础 Camera/Scene/Object/Material/Primitive ABI；不改变 Shader 寄存器、数组容量、字段顺序、packing、`sizeof` 和 `offsetof`，不顺便调整资源生命周期。

## Architecture Constraints

- 允许 C++/HLSL 共用头只有 `ShaderInterop.h`（稳定）和 `ShaderFeatureInterop.h`（Feature）；依赖方向只能 Feature → Core。
- 新头仅包含真正 CPU/HLSL 共享的结构体与相关 ABI 枚举/常量；HLSL-only 的 Surfel、Fog、LensFlare 数据继续保留在已有 `.hlsli`，纯 C++ 数据不必塞入 Feature 头。
- 禁止全局 `common.hlsli`、`cbuffer.hlsli` 自动包含新头；禁止把新头重新挂到 `RenderConstants.h`、`Buffer.h`、`PipelineState.h` 等高扇出入口。
- 在 Feature 头 C++ 分支正确打开/关闭 `namespace Ailu::Render`；沿用当前 HLSL 宏/type 策略，不重复定义结构体、宏；类型断言迁入新头。
- Shader ABI 的跨语言验证严格执行；不能仅依赖 `sizeof(T)%16==0` 作为 StructuredBuffer 布局正确性证明。

## Baseline

基于上传 ZIP，`PrimitiveGIData` 使用于 `Renderer.cpp`、`FrameResource.cpp` 和 `primitive.hlsli`；两种 Static Probe 数据使用于 `StaticDiffuseProbeSystem.cpp`、`Renderer.cpp`、`FrameResource.cpp` 和 `static_diffuse_probe.hlsli`；三种 Unified Light 数据主要使用于 RT 相关 C++ 与 `ray_trace/gpu_scene.hlsli` / PathTrace。`PackageManifest.cpp` 目前只显式加入基础共享头。M0 静态扇出 363/555 是**当前文件级 C++ 基线**，迁移类型时必须保持同口径再测。

## Target Outcome

只新增 `ShaderFeatureInterop.h` 一个源码头；6 个目标类型从 Core 迁移到 Feature 后不出现重复定义、ODR 或 shader 编译错误；普通 C++ 头/Shader 无新 Feature 传递依赖；C++/GPU ABI 以及 CPU 上传字节数与基线一致。通过 M3 自包含、HLSL 编译及 Cook 检查后才能进入 M4。

## Relevant Files

- `Engine/Inc/Render/{ShaderInterop.h,ShaderFeatureInterop.h,Renderer.h,StaticDiffuseProbeSystem.h,RayTracing/SceneRayTracingProxy.h}`；`Engine/Src/Render/{Renderer.cpp,FrameResource.cpp,StaticDiffuseProbeSystem.cpp,RayTracing/SceneRayTracingProxy.cpp}`、RT Features 使用点。
- `Engine/Res/Shaders/hlsl/{primitive.hlsli,static_diffuse_probe.hlsli,ray_trace/gpu_scene.hlsli,ray_trace/rt_common.hlsli,ray_trace/PathTrace/*}` 等实际命中文件。
- `Engine/Src/BuildPipeline/PackageManifest.cpp`、实际 Player 拷贝/Shader Cook 脚本及 Shader Artifact Cache tests。

## Milestones

M3 内按 Static GI → Unified Light → Shader Package 顺序小步实现，每步按当前阶段完成构建/Shader Gate；全部通过才进入 M4。

## Current Milestone

M3 已完成（USER-WAIVED 两个运行/target gate）；全局下一阶段见 `progress.md` 的 M4。

## Progress

- [x] 创建 `ShaderFeatureInterop.h`；只单向包含 Core，核心头无 Feature 反向依赖。
- [x] 搬迁 Static GI 3 个类型及 Unified Light 3 个类型/宏；保留字段顺序并增加大小与关键成员偏移断言。
- [x] HLSL 实际消费点加入局部 Include；PackageManifest 和 Player staging 加入 Feature 头。
- [x] Engine + Editor Debug 构建、Player 构建、生产 Shader Cook（77 个 shader、206 个 variant）通过。
- [x] ShaderCookSmoke 使用真实 Core/Feature 头验证 package-mode include 与 Feature-only cache invalidation；无关 Compute 和 RT library variant 保持缓存键。
- [x] GPU ABI/StructuredBuffer record layout reflection：6 个结构体的反射尺寸和成员 offsets 与 C++ 一致。
- [~] Player 受控帧 runtime capture：用户于 2026-11-20 放行；保留此前未取得受控帧 CSV 的记录，不作为 PASS。

## Decision Log

2026-11-20：允许 1 个 Feature ABI 新头，替代上一版严格 0 新文件；这是防止后续每次新增 Feature 类型都触碰全局高扇出头的最小长期方案。

## Surprises & Discoveries

- `primitive.hlsli` 有 `PrimitiveGIData` 直接依赖，意味着一个公共 Feature 头并不能让 Feature Shader 间完全互不影响；本轮选择明确接受，而非违背“少文件”约束。
- 新头若不加入 `PackageManifest.cpp` 的 staging，开发环境成功不代表 Player / strict Shader 包可运行。

## Validation

1. C++ `sizeof`/`offsetof` 静态断言与 DXC `ID3D12ShaderReflection` 检查均通过。对 6 个 StructuredBuffer 绑定确认 `D3D_SIT_STRUCTURED`；通过同一 HLSL record 类型的反射成员 offsets/数组 extent 重建 record size，并与 C++ `sizeof` 比较：144、64、144、112、16、16 字节，全部匹配。未做 GPU readback。
2. `cmake --build --preset build-debug` 和 `cmake --build --preset build-debug --target Player` 通过。Feature 头经 C++ TU 使用并编译；未单独运行无 PCH 头编译。
3. `ShaderCookSmoke --cook-engine Engine/Res <task-artifacts>` 通过，真实生产 shader 树 77 个 shader、206 个 variants 均由 Engine Cook API/DXC 编译。Cook 首轮发现并促成修复根目录 HLSL Feature include 多一级 `../` 的路径问题。
4. Feature cache fixture 使用真实 Core/Feature 头并通过 `AL_PACKAGE_SHADER_INTEROP` 路径编译；仅改 Feature 头后，使用该头的 graphics variant 失效，而无关 Compute 和 RT library key 稳定。普通 `ShaderCookSmoke` 也通过。
5. Player Debug 构建通过，并在开发 staging 目录检查到与源码 hash 一致的 Feature 头。原有 467 文件、约 234 MB 的 package 目录未覆盖；在新建的任务专属目录执行了相同 staging copy 步骤。两份 Feature 头（`Data/Inc/Render` 和 `Data/Engine/Shaders`）以及旁置 Core 头 hash 与源码一致。用户放行实际 `package_player` target gate。
6. 对 isolated strict package 的 `Data/Engine` 运行 Engine Cook API：77 个 shader、206 个 variant 全部通过，验证 package-mode 宏分支及 production HLSL 的相对 Include。`--e2e-capture` 未取得受控帧 CSV；用户放行 Player runtime gate，不作为 PASS。
7. 源码检查确认 Core、`RenderConstants.h`、`Buffer.h`、`common.hlsli`、`cbuffer.hlsli` 均不 Include Feature 头；未重测最终静态 Include 影响面（留到 M4）。

## Acceptance Criteria

- [x] 只新增 1 个源码头 `ShaderFeatureInterop.h`；单向依赖，no core/common auto-include。
- [x] 6 个目标结构体只有一处定义；原字段、成员顺序保持不变，并用 C++ size/offset 断言固定布局。
- [~] C++/HLSL/Shader Cook/Player 验证：C++、HLSL、Cook、Player build 和 isolated package Cook 通过；Player runtime 与实际 package target 经用户放行。
- [x] 普通 Shader 变体在仅 Feature 头变化时无需失效（用缓存数据验证）。
- [x] GPU ABI record layout：DXC reflection 成员顺序、offset、array extent 重建尺寸与 C++ `sizeof`/`offsetof` 全部一致；原字段顺序和寄存器未改。

## Known Follow-ups

未来如 `ShaderFeatureInterop.h` 自身成为高扇出入口，再基于测量决定是否按 GI、Ray Tracing 等拆分；当前禁止预先创建多个文件。

## Outcomes

M3 **PASS_WITH_USER_WAIVERS**. C++ Debug/Player build、production Shader Cook、isolated package staging/Cook、package-mode HLSL include、Feature-only cache invalidation 和 GPU ABI record-layout reflection 通过。Player runtime capture 与会清理现有包目录的 `package_player` target 经用户放行；不记作 PASS。

## Resume Protocol

先读 README、progress 与本文件，对照上传 ZIP 确认类型仍在相同位置。一次迁移一组类型并记录验证；任一步失效留在 M3，禁止进入 M4。
