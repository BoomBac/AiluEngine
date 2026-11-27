# AiluEngine — Cross-Backend Light Transport Library ExecPlan

> 类型：分阶段 ExecPlan · 面向 Codex / 实现 Agent\
> 状态：M6 A/B/C已放行，M7审计、LT-L005生成环境支持、Jobs异步Surfel与实时进度补充已交付并验证，待M7独立验收、未归档。D43排除CPU高级玻璃/MNEE；详见progress。\
> 基线参考：GitHub `master` @ `34fc58931e60c8319943f78ff38a4d0e016ff35b`\
> 首个可用交付点：M4 — CPU 静态 Surfel 参考辐照度填充。最终目标：同一份光传输算法在 CPU、DXR、Software GPU 三种后端运行。

## 1. Purpose

当前 AiluEngine 已有 Compute 与 DXR Path Tracer，共享 HLSL 光传输核心，但核心仍耦合 GPU 资源访问和图像输出。建立 C++ / HLSL 单一算法源码、独立场景访问与求交适配，可以使 CPU 成为可断点、可逐光线分析的参考后端，避免为 Surfel、DDGI 等功能重复实现光照算法。

近期需求是：CPU 静态放置 Surfel 后，使用固定采样序列和足够多的光线在 CPU 上计算单次间接漫反射辐照度，显式填充现有 Surfel 点集并上传 GPU，隔离 Placement、Integration 与 Reconstruction。之后用同一积分器在 DXR / Software GPU 上运行并进行三端交叉验证。

## 2. Scope

- 整理 RNG、方向采样、BRDF/BSDF、PDF、MIS、光源采样及路径积分，使可共享算法由 C++ 和 HLSL 编译；保留既有 GPU 渲染行为。
- 建立只读 CPU Trace Scene，复用 CPU Mesh 数据、`BVHBuilder` 和统一光源描述，实现 closest/any hit 与表面恢复。
- 建立与像素、相机及渲染输出无关的 Irradiance / Path Integrator 和后端访问约定。
- 接入现有 Surfel Debug / Placement 数据流程，支持常量、解析梯度和 CPU 参考辐照度填充；后续三端同积分器 A/B。
- 建立单元测试、跨后端数值测试、统计收敛测试、现有 GPU Path Tracing 回归测试。
- 按阶段补齐当前 Path Tracer 的材质、光源、环境重要性采样与基础透射能力；GPU保留MNEE，D43明确不要求其CPU迁移。
  不支持的功能必须显式报告，范围与实测覆盖分别列入M7能力矩阵。

## 3. Non-goals

- 不实现生产级 Surfel GI、GPU 动态 Placement、Reconstruction/插值、Surfel 生命周期、多次间接缓存传播或 DDGI 改造。
- 不新增 CPU RHI，不重构 Renderer、RenderGraph、资产系统或统一任务调度框架。
- 不追求 CPU 实时渲染、CPU SIMD/Embree、动态/蒙皮几何、TLAS/BLAS 实例化 CPU 优化；使用静态世界空间 BVH。
  后续用户明确要求的 JobSystem 加速与异步 Surfel 烘焙见[独立补充](followup-async-cpu-tracing/README.md)。
- 不强行共享 CPU/GPU BVH 遍历、GPU 资源布局、纹理存储或 Shader Entry Point；不构造通用 HLSL 模拟器或新的 DSL/代码生成器。
- 不要求 CPU 与 GPU 浮点结果逐位相同，不用降低 GPU 画质或移除现有特性来获得一致性。
- 不擅自为全引擎增加 CPU 纹理/网格常驻副本；缺失资源能力按明确的阶段能力边界处理。
- 不提供CPU高级玻璃/MNEE/焦散求解器，不新增嵌套介质或透明阴影；D43收窄M7，已有基础StandardSurface opt-in保留。

## 4. Architecture Constraints

### 4.1 目标依赖关系

```text
Path Tracing Renderer / Surfel Debug / Future GI Consumers
                          |
             Light Transport Integrators
         (Path / Irradiance, no screen state)
                          |
             Shared Transport Algorithms
       (RNG, BSDF, sampling, light PDF, MIS)
                          |
            Compile-time access contract
                 /        |        \
          CPU adapter   DXR adapter  Software GPU adapter
                |          |             |
          CPU snapshot   DXR scene     GPU BVH scene
```

上图是逻辑调用关系，不意味着共享数学必须依赖场景访问。数学层应为纯函数；只有积分器及场景相关光源求值依赖访问约定。Renderer/Feature 负责资源生命周期、调度、输出、上传，不反向进入算法层。

### 4.2 全局规则

1. **单一算法源码**：相同能力/配置下 RNG、采样、BSDF、PDF、MIS、积分逻辑只存在一个有效实现。旧 GPU 文件可保留为兼容 include wrapper，不维护另一份公式。M3 独立的单次间接积分入口与 M5 通用路径循环允许暂时并存，但公共 transport step 必须复用，M5 验证后不得保留分叉的 CPU 专用积分算法。
2. C++ / HLSL 通过轻量私有兼容头、显式类型/构造、少量 `LT_*` 宏共享；C++ namespace 隔离，避免宏外泄。适配 ALMath 的真实运算语义，不假设向量乘法、矩阵布局与 HLSL 相同。M1 验证引擎 C++ 和实际 DXC/Shader 包含路径；不增加生成两份源码的工具链。
3. CPU adapter 使用显式只读场景上下文；HLSL adapter 可通过既有绑定获取资源，传递可移植的逻辑 context 或编译期参数。不要跨语言强行统一资源句柄，不增加热路径虚函数、`std::function`、每条光线的后端 switch；按 CPU 调用入口或 GPU shader permutation 在编译/调度时选定后端。
4. 最小求交约定包含 world-space origin/direction、`t_min/t_max`、mask、hit kind、primitive/triangle/material ID、barycentrics、front face。方向归一化、t 参数、绕序、面剔除、normal orientation、命中区间、透明/null event、ray offset 必须在契约中明确。几何命中与材质/光源恢复分层；避免二次求交或重复材质解析。
5. CPU scene 是按显式操作构建的不可变快照，拥有或安全持有其输入；不长期保存可被 ECS、资产热重载或 GPU 前后台 buffer swap 改写的裸指针。几何、材质、光源与 ID 映射必须属于同一版本。场景提取适配器可依赖引擎，纯算法库和 CPU 求交不依赖 RHI/RDG。
6. 使用现有 CPU Mesh、`BVHBuilder`、CPU 光源 cache；不要求 GPU readback，不将 bindless index 当 CPU texture 指针。不扩张 `ShaderInterop.h` / `ShaderFeatureInterop.h` 的依赖范围；算法类型不等同于 GPU ABI。跨 buffer 边界保留原有 layout/static_assert。
7. 三端功能支持按 feature profile 声明，不支持的场景/材质/光源/选项明确拒绝或报告；不能静默当 Lambert、白纹理、黑环境或忽略光源。M3/M4 限定静态不透明基础场景；后续在 M6/M7 扩展。现有 GPU 功能不能被这些限制反向削弱。
8. 保持现有 GPU shader entry points、资源绑定、permutation、OIDN guides、ReSTIR DI、时域累积和 denoise 行为，除非当前 Milestone 明确负责迁移且有回归测试。`TracePath` 原有深度语义不得被 Surfel 语义悄悄改变。
9. CPU Surfel Placement 为另一独立任务（`cpu-surfel-placement-execplan.md`）。本任务消费固定点集，不修改生成算法、间距、Surface ID 或重建核；如需要新字段，先记录最小契约并与 Placement 实际接口协调。M4 允许已有 Debug Source/手工 fixture 先验收，但必须明确实际 Placement 集成是否完成。
10. 遵循工程风格：变量小写下划线，成员 `_` 前缀，静态变量 `s` 前缀，常量 `k` + 驼峰，类型/函数驼峰；160 列。共享 HLSL 既有命名可保留兼容 wrapper，禁止为改名造成无关 churn。
11. 单 Milestone 只修改其责任范围；每阶段独立编译、测试、记录真实结果，未通过不进入下一阶段。不得修改基准图、误差阈值、关闭特性来掩盖回归。没有 DXR 设备或测试无法运行必须记录 blocker，不得写 Pass。任何跨阶段豁免需用户明确同意并记录。

### 4.3 最小逻辑接口（参考，并非要求创建所有类型）

```cpp
// Names / signatures are illustrative. Use the actual project math and integer types.
struct TransportRay { Vector3f _origin; float _t_min; Vector3f _direction; float _t_max; uint32_t _mask; };
struct TransportHit { uint32_t _kind, _primitive_index, _triangle_index, _front_face; float _t; Vector2f _barycentrics; };
// Adapter operations (compile-time selection, explicit context where applicable):
// TraceClosest(ctx, ray), TraceAny(ctx, ray), LoadSurface(ctx, hit, ray)
// GetLightCount(ctx), LoadLight(ctx, id), GetLightSelectionPmf(ctx, id), SampleLightIndex(ctx, u)
// LoadMaterial(ctx, id, uv), SampleTexture(ctx, handle, sampler, uv, lod)
// EvaluateEnvironment(ctx, direction), SampleEnvironment(ctx, rng), PdfEnvironment(ctx, direction)
// Optional advanced: LoadPathTriangle, light lookup and light-hit queries.
```

优先从已有 `TraceRayDesc`, `TraceHit`, `PathHit`, `PathBounceSample`, `Material`, `TraceContext`, `LightSample` 提取必要契约；不无意义复制/更名所有类型。CPU 侧渲染数据取用由 snapshot adapter 负责，不要求所有操作在第一阶段实现。

## 5. Baseline

源码静态调查基于上述 commit，未实际构建/运行。若当前 checkout 更新，以本地实际代码为准，在 M0 记录差异；不回退用户新提交。

- `PathTrace/path_tracer_core.hlsli` 有 `TracePath(uint2 pixel, ..., uint max_depth, inout RandomCtx)`，共享 DXR/Compute；包含直接光、MIS、BSDF bounce、RR、介质吸收与 OIDN guide 输出。到达 `max_depth` 仍计算终止线段 miss/light/emission。
- `path_tracer_compute_backend.hlsli` 与 `path_tracer_dxr_backend.hlsli` 提供 `TracePathRay`, `TracePathSegment`, `IsPathOccluded`, `LoadPathTriangle`；前者使用软件求交，后者使用 DXR payload/TraceRay。另有 `ray_query.hlsli` 根据 `AL_RAY_QUERY_DXR_INLINE` 选择 inline DXR 或 software。
- `sampling.hlsli` 约 967 行，包含 RNG、GGX/VNDF、玻璃、光源采样，依赖 `brdf.hlsli` 与 `rt_common.hlsli`；后者依赖 GPU 定义。`path_tracer_light_common.hlsli` 混合光源数学与 buffer 读取；material/environment/manifold 同样存在资源访问。
- `SceneRayTracingProxy::RebuildPackedBuffers()` 使用 Mesh CPU 顶点、法线、UV、切线、索引。Proxy 有统一光源和 sampling table CPU cache (`GetUnifiedLights`, `GetUnifiedLightSamplingTable`)；path-light lookup cache 私有。其 slot/资源依赖 GPU，不能作为共享库依赖。
- `BVHBuilder::Result` 含 `_nodes`, `_reordered_indices`；需核实节点编码、根、退化输入和现有 CPU traversal/geometry utilities。
- `SurfelGIFeature` 在此基线主要为 Debug host；`SurfelDebugSource::SetPoints`, `UploadIfDirty`, `Points` 已存在；`SurfelDebugData` 含 irradiance/sample count、64B layout、`kMaxDebugSurfels = 4096`。需核实实际容量检查和后续 CPU Placement 分支状态。

## 6. Target Outcome

**中期（M4）**：固定静态 Surfel 点集可显式选择常量、解析梯度、CPU 单次间接参考；使用正确的线性 HDR irradiance，任意点可复现并逐光线检查。CPU 求交及积分不依赖 GPU 设备；只在最终显示时通过既有 GPU 上传路径。不得改变点的位置/法线/ID/数量。此阶段即可开展用户的光照累积/重建实验。

**最终（M7，D43修订）**：对声明支持的基础profile共用光传输算法，审计访问边界、ownership、打包与验收证据，提供能力矩阵和操作说明。
GPU保留既有MNEE/高级玻璃，CPU明确不支持该范围；不再要求CPU MNEE迁移或其solver三端验收。已有失败/未运行项保持原事实，
不能将用户放行写成完整三端对等。最终交付区分可用CPU参考基础设施、GPU高级路径与已知限制。

### 功能能力交付矩阵（计划，不是当前结果）

| 能力 | 首次交付 | 目标 |
|---|---|---|
| RNG / Sampling / MIS / BSDF 数学共享 | M1 | 三端同源；逐步扩大覆盖 |
| 静态三角形 closest / any | M2 | CPU 独立通过 oracle |
| 基础静态不透明 single-bounce irradiance | M3 | CPU + 共享积分实现 |
| CPU Surfel 手动参考数据填充 | M4 | Editor 可显式触发与查看 |
| 统一 Path / Irradiance Integrator + 三端对照 | M5 | 普通不透明 profile 对等 |
| CPU 纹理、环境 CDF、现有材质/光源、透射等 | M6 | 扩展 GPU 现有 profile 对等 |
| 最终架构/能力/证据审计 | M7 | D43排除CPU高级玻璃/MNEE；GPU保留，残余缺口明确记录 |

## 7. Relevant Files

均为基线实际路径；新目录由 M0/M1 依据工程 build/package 机制决定，不预设重复结构。

| 路径（相对仓库根） | 用途 |
|---|---|
| `Engine/Res/Shaders/hlsl/ray_trace/PathTrace/path_tracer_{core,common,material,light_common,environment,manifold,bindings}.hlsli` | 现有积分/数学/资源访问拆分 |
| `Engine/Res/Shaders/hlsl/ray_trace/PathTrace/path_tracer_{compute,dxr}_backend.hlsli` | GPU 适配器 |
| `Engine/Res/Shaders/hlsl/ray_trace/PathTrace/{Raytracing.hlsl,raytrace_gi.hlsl}` | GPU 入口、回归范围 |
| `Engine/Res/Shaders/hlsl/ray_trace/{rt_common,sampling,hit,ray_surface,ray_query,ray_query_dxr,ray_query_software,gpu_scene}.hlsli` | 类型、采样、求交、场景访问 |
| `Engine/Res/Shaders/hlsl/{brdf,brdf_helper,material_sampling}.hlsli` | 共享数学/纹理语义参考 |
| `Engine/Inc/Framework/Math/{BVHBuilder.h,Geometry.h}` 与 `Engine/Src/Framework/Math/BVHBuilder.cpp` | CPU BVH 与数学 |
| `Engine/{Inc,Src}/Render/RayTracing/SceneRayTracingProxy.{h,cpp}`（分别取对应扩展名） | CPU 场景提取参考、统一光源 |
| `Engine/Inc/Render/{ShaderInterop.h,ShaderFeatureInterop.h}` | 既有 GPU 数据 ABI，不扩大依赖 |
| `Engine/{Inc,Src}/Render/Features/{SurfelGI,SurfelDebugData,RayTraceGI}.{h,cpp}`（对应扩展名） | Feature 集成与 GPU 基线 |
| `Editor/{Inc,Src}/Inspector/ComponentEditors/SurfelGIComponentEditor.{h,cpp}` | 现有编辑器入口 |
| `Test/PathTracer{Car,Glass,ShadingNormal}EditorAcceptance.mjs`, `Test/PathTracingDenoiserSmoke.cpp`, `Test/RayTraceGIPsoCacheGpuAcceptance.cpp` | 已有测试候选，M0 确认执行条件 |

[基线仓库快照](https://github.com/BoomBac/AiluEngine/tree/34fc58931e60c8319943f78ff38a4d0e016ff35b)。

## 8. Milestones

| Milestone | 独立验收产物 | 文件 |
|---|---|---|
| M0 | 当前行为、功能矩阵、可重现基线及运行命令 | [m0-baseline.md](m0-baseline.md) |
| M1 | 双语言可编译数学核心，GPU 无回归 | [m1-shared-math.md](m1-shared-math.md) |
| M2 | 无 GPU 的静态 CPU scene / BVH 查询 | [m2-cpu-trace-scene.md](m2-cpu-trace-scene.md) |
| M3 | CPU 可验证单次间接辐照度积分 | [m3-irradiance-integrator.md](m3-irradiance-integrator.md) |
| M4 | 编辑器 CPU 填充、固定点集与数据导出 | [m4-surfel-reference.md](m4-surfel-reference.md) |
| M5 | 三端共享路径积分、跨后端验收 | [m5-unified-integrator.md](m5-unified-integrator.md) |
| M6 | 材质、纹理、环境、透射及光源对等 | [m6-feature-parity.md](m6-feature-parity.md) |
| M7 | D43范围下的最终审计、能力矩阵与使用说明 | [m7-advanced-and-final.md](m7-advanced-and-final.md) |

推荐顺序 M0 → M1 → M2 → M3 → M4（用户可开始 Surfel 实验）→ M5 → M6 → M7。M4 是正式 checkpoint，不需要等待其后的通用 PT 高级能力。

## 9. Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes

全部维护在 [progress.md](progress.md)，不得在每个 Milestone 重复维护多份全局状态。各 Milestone 文件仅写当前阶段的实现细节和验收。
当前状态以progress为准；M5依据D32、M6 Gate A/B/C依据D35/D38/D42放行；当前为[M7](m7-advanced-and-final.md)。
M7后已补齐[LT-L005生成环境支持](l005-results.md)；新增实现由该补充的新构建/测试覆盖，原M7无代码变更的历史观察保留。

## 10. Known Follow-ups

- [LT-L006–008](known-limitations.md)：镜像StandardSurface法线约定、完整场景/视觉验收缺口和CPU高级玻璃排除；D42放行C，D43收窄M7。

- [LT-L003/LT-L004](known-limitations.md)：native cube角点数值、当前设备DXR限制仍Open；原始Fail/NotSupported保留。
  LT-L005已补齐生成环境的显式GPU-to-CPU快照入口并验证关闭，见[l005-results.md](l005-results.md)。

- [LT-L001/LT-L002](known-limitations.md)：native anisotropic SampleLevel与任意sRGB border精度对等限制；用户按D35放行Gate A，CPU明确拒绝行为保留。

- [LT-001：生产 DXR MNEE HDR 回归](known-defects.md)：M5用户放行遗留，未修复；保留失败/未运行矩阵及复现入口。
- GPU 动态 Surfel Placement、重建核/空间索引及实时累积预算；本计划只提供可控输入和参考积分器。
- 大场景 CPU TLAS/BLAS、SIMD、并行/任务调度和动态场景；只有性能/内存证据才启动。
- Lightmap Baking / DDGI 复用该库、通用路径记录 UI；本次不新增这些功能。
- 完整嵌套介质、复杂透明阴影、CPU 高级纹理过滤等超出现有 GPU 行为的算法增强；不得混在等价重构中。

## 11. Resume Protocol

1. 只读本 README、`progress.md` 与 Current Milestone 文件，必要时查实际相关源码/已完成阶段的验收记录，不默认加载其余 Milestone 全文。
2. 确认 git 状态、分支、用户修改、当前阶段验收和未解决 blocker；禁止重置、覆盖、删除他人工作。
3. 更新实际 Relevant Files、命令和基线 SHA；执行当前 Milestone 最小改动，维持持续可构建状态。与 CPU Placement 等并行任务不抢写同一 Feature/Editor 文件；集成前协调接口和所有权，若冲突记录而非擅自重构。
4. 运行阶段全部验收；保存日志/图像/数值文件相对路径，区分 Pass / Fail / Not Run。失败只修当前阶段，不扩大 Scope。
5. 更新 progress：实际变更、Decision Log、发现、验证、blocker、下一步。通过后才更新 Current Milestone。M4 单独提交可供用户验证的操作说明和结果；后续按同样门禁推进。
