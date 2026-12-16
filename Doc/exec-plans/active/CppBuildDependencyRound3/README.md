# AiluEngine C++ 编译依赖优化第三轮 — ExecPlan

> Baseline: 2026-12-15 午间复采（Editor Debug Rebuild 549.900s）  
> 执行方式：逐阶段实现和静态验收，全部完成后统一 Debug 编译；用户 2026-12-15 本次明确授权覆盖原计划的禁止编译条款。  
> 本计划为待执行方案，所有任务初始状态均为 Pending；不表示已修改源码。

## Purpose

在上一轮资产导入、Scene Streaming、Entity、GPU Registry、ShaderBindingLayout 和 RenderFrameContext 隔离的基础上，继续消除高扇出公共头的非必要依赖。优先切断 `Physics2DComponents → Component → Mesh → Buffer` 及 `Scene → Component`，其次隔离诊断、渲染管理状态和反射实现，最后减少 Vector 格式化模板的重复实例化。

目标不仅是减少 Rebuild 工作量，还要缩小修改组件、Mesh、池管理器和反射注册实现时的增量失效范围。8 分钟是后续性能测量的规划目标，不是本次静态验收指标，也不是对本批收益的承诺。

## Scope

覆盖上一轮分析中的全部十项，组织成五个可独立静态验收的 Milestone：

1. Component → Mesh 前向声明；Mesh → Buffer 前向声明。
2. ComponentTypes 合同提取；Scene.h 脱离 Component.h。
3. CpuPayloadContext 独立；Shader 名字注册表隔离。
4. RenderTexturePool / BackBuffer 状态隔离；VertexBufferLayout 独立。
5. Type.h 非必要依赖及静态注册状态治理；Vector ToString 格式化外移。

只修改必要的第一方声明、实现、消费者 include、反射生成输入及构建源清单（如果需要）。优先使用现有实现文件承载外移逻辑；新增 CPP 前检查实际仓库目标归属，不猜测 CMake 自动收集规则。按正常 codegen/build 流程更新反射产物，不手改 generated；全部修改后统一 Debug 编译并运行必要的 CPU smoke。

## Non-goals

- 不重新拆分已完成的 AssetSystem facade、ImportSettings / IParser、EntityTypes、SceneStreamingTypes、GpuResourceRegistry、ShaderBindingLayout 或 RenderFrameContext。
- 不全面按族拆分 Component / AssetDocument；不重构 ECS、反射框架、PSO Cache、RHI、RenderGraph、资产系统、GPU 同步协议或 Lua generator。
- 不调整 CMake preset、PCH 内容、/MP、/m、/Zi、链接选项、Unity Build、C++ Modules 等构建策略。
- 不以删除功能、裁剪 API、改变运行时语义或新增每对象堆分配换取编译收益。
- 不进行头文件 touch 性能实验、完整 Editor、GPU 或视觉验证。用户本次明确授权的统一 Debug 编译和针对性 CPU 验证属于验收；所有未验证事项如实记录。

## Architecture Constraints

- 值成员、继承、模板实例化、inline 调用及生成代码的完整类型需求必须保留；仅在满足条件时前向声明。禁止以新的万能头、PCH 或聚合兼容头兜底缺失依赖。
- 保持 namespace、公开类型名、字段布局、反射标识、稳定组件 ID 字符串、序列化字段及旧资产兼容；无意改变 ABI。新增跨 DLL 非 inline 函数必须核对现有导出策略。
- 原有 API 签名、默认参数、返回值/引用语义、错误处理及线程语义不变。禁止因本地无调用而直接删除公共 API。
- 保持 GPU lease、FrameTicket、Fence、前端所有者线程、资源注册/释放和 shutdown 顺序；不改变锁范围与 ID 分配。
- 保持静态注册生命周期与 Engine / Editor / Player / 插件链接边界；不能将静态初始化顺序风险从头文件迁移到另一个翻译单元而不处理。
- 运行时热路径保留原有 inline 数学、ID 快速路径、ECS 访问和 PSO TLS cache。不得引入新的 PImpl、虚调用、容器复制或锁作为通用编译优化手段。
- 遵循项目代码风格：局部变量 snake_case、成员 _snake_case、静态变量 s 前缀、常量 kCamelCase、类型和函数 PascalCase；尽量 160 列内，迁移旧接口时不做无关重命名。
- 保留工作区既有修改；不 reset、checkout 覆盖、清理无关文件或修改第三方代码。generated 文件由正常 generator 产生，不允许手改伪造反射宏。

## Baseline

依据 `2026-12-15-current-cpp-compile-diagnosis.md` 和 `AiluEngine_Source(4).zip`。报告采集配置 i7-8700 / 32GB / MSVC v145 / x64 Debug / Unity OFF / Lua ON / private PCH。源码为 dirty workspace，HEAD 不能单独标识采集版本；执行前以实际工作区为准核实以下符号，发现偏差记录后适配，不重复实施已完成项。

| 指标 | 上午 | 午间 |
|---|---:|---:|
| Rebuild 墙钟 | 714.102s | 549.900s |
| FE 累计 elapsed | 5638.086s | 4684.319s |
| BE 累计 elapsed | 885.583s | 753.202s |
| Engine CL task union | 402.969s | 325.156s |
| Editor CL task union | 164.291s | 148.219s |
| Engine Link | 42.002s | 14.311s |
| TU | 903 | 907 |

| 当前证据 | 累计 inclusive | 实际 TU |
|---|---:|---:|
| Component.h | 265.550s | 233 |
| Type.h | 164.301s | 389 |
| Buffer.h | 146.023s | 347 |
| Mesh.h | 140.942s | 253 |
| Physics2DComponents.h | 115.325s | 110 |
| Texture.h | 111.043s | 275 |
| Scene.h | 101.999s | 139 |
| Component → Mesh | 122.067s | 223 |
| Mesh → Buffer | 72.544s | 176 |
| Physics2DComponents → Component | 111.458s | 79 |
| CpuPayloadContext set 模板 | 12.525s | 429 |
| Vector 格式化匹配模板族 | 8.942s | 535 |

这些是带插桩的单次观察值；inclusive 边及模板存在嵌套，不可求和，不可直接换算为墙钟节省。无原始 ETL、tlog 及完整热点附录时不得编造数据。上一轮 Scene、IParser 和 ranges 收窄已生效。

## Target Outcome

- 不再存在本计划指定的无必要直接 include 边；非实际使用者不再通过新的间接聚合路径重新进入同一依赖。
- 保留 Scene 原有 `GetAllStaticRenderable()` 的按值复制语义，或在无法静态证明兼容性时记录阻塞而不删 API。
- 管理器、反射注册状态及诊断去重集合不再成为所有基础值类型使用者的解析前提。
- 所有已迁移消费者显式依赖实际使用的最小头；现有反射生成规则、跨 DLL 符号及目标源清单一致。
- 最终交付为源码变更、静态检查结果和明确的未验证项。没有编译器成功证据时只能报告 `Implemented / Static checked`，不能声称 build pass、运行时通过或加速已实现。

## Relevant Files

路径以仓库根为准，以下 `I = Engine/Inc`、`S = Engine/Src`。需扫描 Engine / Editor / Player / 插件 / 工具（实际存在的目录）及 generated 消费者，不限此表。

| Milestone | 源码入口 / 主要新增文件 |
|---|---|
| M1 | I/Scene/Component.h, I/Render/Mesh.h, I/Render/Buffer.h, I/Framework/Math/Geometry.h, I/Render/RenderConstants.h, S/Render/Mesh.cpp, S/Scene/Component.cpp（如存在） |
| M2 | I/Scene/EntityTypes.h, Entity.h, Entity.inl, ComponentManager.h, Scene.h, 新增 ComponentTypes.h, I/Physics/2D/Physics2DComponents.h, S/Scene/Scene.cpp, I/Assets/AssetDocument.h |
| M3 | I/Framework/Common/CpuPayload.h, 新增 CpuPayloadContext.h, S/Framework/Common/AssetSystem.cpp, WidgetAsset.h/.cpp（实际路径搜索）, I/Render/CoreType.h, 新增 ShaderNameRegistry.h/.cpp（或现有 CPP）, Shader.h/.cpp, Material.h/.cpp, RayTracingShader.h/.cpp, S/RHI/DX12/D3DShaderReflectionUtils.cpp |
| M4 | I/Render/Texture.h, TextureTypes.h, RenderFrameTicket.h, S/Render/Texture.cpp, 新增 RenderTexturePool.h/.cpp, I/Render/PipelineState.h, Buffer.h, RenderConstants.h, 新增 VertexInputLayout.h, S/Render/PipelineState.cpp |
| M5 | I/Objects/Type.h, ReflectTemplate.h, Object.h, S/Objects/Type.cpp, I/Render/PostprocessSettings.h, I/Scene/Component.h, I/Framework/Core/ReflectionMacros.h, I/Framework/Math/Vector.hpp, MathCommon.hpp, 实际 AiluMath 源清单及导出配置 |

源码压缩包只有 Engine/Editor 子树，缺完整根 CMake、AHT 工具配置等；实际执行时检查完整仓库，不能假定新增 CPP 被编译或新头会被扫描。

## Milestones / Milestone Overview

1. [M1](m1-component-mesh.md)：Component / Mesh / Buffer。
2. [M2](m2-component-scene.md)：ComponentTypes / Scene。
3. [M3](m3-diagnostics-shader.md)：CpuPayloadContext / ShaderNameRegistry。
4. [M4](m4-pool-layout.md)：RenderTexturePool / VertexInputLayout。
5. [M5](m5-reflection-vector.md)：Type / Vector。

## 全局规则

以本次用户指令为准：全部实施后使用 `cmake --build --preset build-debug` 统一验证。各 Milestone 以静态检查独立验收后推进。
不手改 generated，不覆盖既有 dirty changes，不测性能、不启动 Editor。源计划其余非目标及架构约束保持。
当前仓库指令要求大任务拆分，因此将源单文件按阶段拆分；原始来源为 `D:/Downloads/2026-12-15-cpp-build-dependency-round3-execplan.md`。

## Known Follow-ups

实际编译耗时收益、触头增量失效范围与 GPU/视觉验证不在本次验收内。

## Resume Protocol

读取 README、progress 和当前 Milestone；核对 git diff，保留已有工作。静态阶段有误先修复，完成所有阶段后统一构建。
