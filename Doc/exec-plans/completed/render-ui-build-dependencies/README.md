# AiluEngine 第四轮 C++ 编译优化 — Render / UI 依赖治理 ExecPlan

> 拆分式执行计划；基线为 2026-12-15 下午复采及 AiluEngine_Source(5).zip。M1–M5 已按静态范围完成，结果见 progress.md。
> 来源：`D:\Downloads\2026-12-15-render-ui-build-dependency-execplan.md`。按仓库大型任务规则拆分，实施范围和静态验收门槛不变。
> 执行模式：集中实现 + 静态检查。每个 Milestone 通过独立静态验收后自动推进，无需人工确认；最后统一审计。不执行编译、链接、运行时测试或性能复测。

## Purpose

在 ECS 组件拆分及基础资源、反射注册表隔离已经完成的基础上，收敛当前新的公共头传播热点：Shader / Material / PSO / CommandBuffer，以及 UI Basic / UIRenderer / Editor Inspector 辅助实现。将稳定值合同与管理实现分开，使真正操作资源、字体、主题、PSO 的消费者才承担其完整定义的编译成本。同时处理明确的小型模板和资产文档实现传播问题。

本轮优先维护运行时性能和架构边界，不追求无条件降低头文件数量或 TU 数量。8 分钟以内 Rebuild 是下一次实测的参考目标，不是本计划的验收条件。

## Scope

- M1：BufferDataTypes 独立、Shader 资源完整类型依赖收敛、Material 的资产注册表及分配器依赖收敛。
- M2：CommandRecordingContext / PsoRuntimeTypes 独立；ImageCaptureTypes 与 CapturePassMetadata 值合同窄化；CommandBuffer 脱离完整 PSO 管理器。
- M3：UIRenderer 帧槽常量与资源/DrawerBlock 依赖隔离；UIStyleId 和 TextLayoutTypes 独立，Basic 脱离完整 UITheme / Font。
- M4：ComponentEditorHelpers 非模板 UI 工厂、样式、布局实现及辅助类方法外移。
- M5：Quaternion 格式化复用、BVH / AnimationEvent 显式 span、SceneLightComponentDocument 光源迁移方法外移；全仓库依赖审计、记录与契约更新。
- 迁移实际消费者，包括 Engine、Editor、Player、SDK 示例、测试、反射输入、Lua 绑定输入与后端；新增实现文件须正确纳入实际 target。保留外部 API 及行为。
- 允许使用已有 AHT / 绑定生成工具执行独立生成（无编译），仅在生成输入确有变化时执行。禁止手工修补生成产物。

## Non-goals

- 不重复第三轮及组件族拆分：ComponentTypes、EntityTypes、13 个组件族、GpuResourceRegistry、ShaderBindingLayout、ShaderNameRegistry、RenderTexturePool、VertexInputLayout、Vector float/double 格式化、CpuPayloadContext、Type 注册状态等已完成成果均保留。
- 不重新设计渲染流水线、CommandBuffer / RHI 抽象、PSO cache、Material 属性布局、GPU 上传分配器、UI 绘制或字体缓存；不将逻辑模块拆为独立构建工程。
- 不为资源对象、命令上下文或 UI 控件引入 PImpl、新堆分配、新拷贝、新锁、新同步或新引用计数路径；不牺牲原有热路径 inline。
- AssetResidencyControl / Pin 的完整生命周期重构、Allocator PageMgr、Type/Meta 公共值布局重构、AssetDocument 全面按族拆分、Shader/ComputeShader 全面按类拆分、Lua 生成粒度优化暂不执行。
- Buffer/Texture 默认名称格式化暂缓：现有匿名 namespace 计数器可能具有 TU 局部语义，不能未经授权改为全局计数或改变并发行为。
- 不调整 PCH、Unity Build、C++ Modules、MSBuild `/m`、`/MP`、编译器/链接器参数、preset、第三方库构建配置；不扩展 BuildDiagnostics 的测量功能（仅允许增加头边界规则）。
- 不执行 full/incremental build、编译器语法检查（含 `-fsyntax-only`）、链接、测试程序、Editor、运行时/视觉测试及 ETL 复采。不把静态检查写成编译或运行时验证。

## Architecture Constraints

1. **稳定合同只包含真实依赖。** 按值字段、基类、枚举默认值、inline 成员访问、模板实例化所需完整类型必须显式引入其所属头；合法的指针/引用/Ref 才前向声明。不得通过 PCH、聚合头或无关业务头补齐依赖。新窄头不允许反向包含原重头或形成循环。
2. **不改变运行时热路径。** 保留缓存容量、布局、hash、PSO request/snapshot 身份、绑定顺序、优先级、资源所有权、原子内存序、版本号、GPU fence、frame slot 与捕获所有权。现有 inline 热路径优先保留，仅移动确有必要或低频的非模板方法。任何新增运行时成本必须停止该项并记录，不擅自重构。
3. **接口及对象契约保持不变。** 保持 namespace、类型名、字段顺序、默认值、枚举底层类型、对齐、访问控制、函数参数与返回类型、const/noexcept、虚函数、默认参数、公开重载与 DLL 导出语义。迁出 inline 定义需检查 Engine/Editor/Player/Math-only 的链接归属，不能以删 API 换编译收益。
4. **反射与生成规则。** 保留 ACLASS/ASTRUCT/AENUM/APROPERTY/GENERATED_BODY 等标记、反射名称、序列化字段、脚本 API；反射头的 generated include 仍位于依赖 include 之后。新增或移动反射输入时按真实 AHT 扫描与输出规则生成；行号变化需要生成时同样处理。生成工具不可用时记录 blocker，不能伪造文件。
5. **公共头自包含。** 每个移除 include 的消费者都需重新检查声明与函数体、默认参数、模板/inl、宏展开、条件编译、生成代码和类型转换；实现端增加真实直接 include。使用文本图辅助审计，不以文本匹配证明 C++ 完整类型或 ABI 正确。
6. **不破坏已完成边界。** 继续保持原 47 条静态契约通过；新增规则必须与现有工具兼容。Component.h 不重新成为公共头入口；不得将 AssetSystem/Registry、GPU Registry、Pool、完整 PSO manager 或 UITheme 重新传播至窄值头。
7. 遵循代码风格：局部变量 snake_case，成员 `_snake_case`，静态变量 s 前缀，常量 kCamelCase，类型及函数 PascalCase，160 列。迁移旧定义优先保持原文，不做全局命名或格式化。
8. 保留 dirty workspace，先记录 git status/diff，不使用 reset、checkout 或清理操作覆盖其他工作；只修改本任务相关文件。原有行为若发现独立 bug，只记录，不顺便修复。

## Baseline

数据来自 `2026-12-15-optimized-cpp-compile-diagnosis.md`（§2–5），以及其前一轮报告。源码基于 `AiluEngine_Source(5).zip` 静态核对；实际仓库可能继续变化，执行前重新确认。

| 指标 | 上轮 | 当前 |
|---|---:|---:|
| Editor Debug Rebuild | 549.900s | 525.331s |
| FE 累计 elapsed | 4684.319s | 4397.457s |
| BE 累计 elapsed | 753.202s | 693.074s |
| 模板事件 | 7,598,333 | 6,369,387 |
| 源码路径 / FE 实例 | 907 / 907 | 917 / 918 |
| Engine CL / Editor CL | 325.156 / 148.219s | 306.795 / 136.253s |
| Engine / Editor Link | 14.311 / 4.973s | 12.155 / 3.895s |

机器 i7-8700 / 6C12T / 32GB，MSVC Debug、C++20、`/MP`、独立 private PCH、Unity OFF、Lua ON。两轮均为 Level 3 单次采集，非隔离 A/B。FE+BE 为并行累计工作量代理，头及模板 inclusive 相互重叠，不能求和或折算出可靠墙钟收益。

| 当前热点 | inclusive s / 路径数 | 证据/切口 |
|---|---:|---|
| Shader.h | 138.399 / 151 | Buffer、Texture、MaterialDrawState；inline Texture* → GpuResource* |
| Material.h | 116.669 / 85 | 完整 Shader、AssetRegistry、Allocator，按值属性/绑定数据 |
| AssetDocument.h | 106.713 / 70 | 光源迁移函数调用 StaticEnum/Enum，实际文档值字段保留 |
| UI/Basic.h | 93.373 / 112 | UITheme 边 34.654s/103；Font 边 12.553s/112 |
| GraphicsPipelineStateObject.h | 91.558 / 89 | CommandBuffer → PSO 边 79.370s/77 |
| UIRenderer.h | 91.033 / 91 | FrameResource 边 31.947s/85；DrawerBlock 边 26.544s/81 |
| ComponentEditorHelpers.h | 89.604 / 43 | 多个普通 inline 工厂与样式函数 |
| CommandBuffer.h | 88.367 / 82 | 按值录制 Context 和 CapturePassMetadata |

已完成事实：本轮无 Component.h 解析事件；Mesh.h 253→74 路径；Buffer.h 347→241；Type.h 389→300；完整 CpuPayloadContext 仅两个解析路径。47 条已有静态边界通过。不得将上一轮已经消除的传播重新列为工作。

### 启动核验

- 确认上述关键结构仍存在；若实际仓库已经完成某一小项，则以证据标记已满足，不重复修改。
- 使用已有静态头边界检查工具（从 `Tools/BuildDiagnostics` 及现有契约入口定位实际命令，不假定脚本名），记录本轮前的规则、include 图、未解析路径和依赖环。
- 清点所有目标（Engine/Editor/Player、Math-only、SDK/Harness）的 source discovery、导出宏与反射生成规则；本地源码包未包含根 CMake 和 AiluMath 实现，不能假设新增 CPP 会自动编入。
- 查找目标符号的全部定义/调用及 `#if AILU_ENABLE_FRAME_DEBUGGER` 等分支，建立变更清单。该步骤是 M1 的前置条件。

## Target Outcome

1. `MaterialDrawState.h` 不再依赖完整 `Render/Buffer.h`；上传/数据版本合同有唯一稳定定义；Shader 对资源完整类型的非必要传播消失。
2. `Material.h` 使用 `AssetRegistryLifetime` 的窄合同，保持两个版本读取热路径 inline；不再直接引入完整 AssetRegistry/Allocator，仅保留实际值依赖。
3. CommandBuffer 能通过窄录制上下文和值类型工作，不再经该路径引入完整 PSO manager/Shader；保留本地 64 项 PSO cache、64 项 inline binding buffer、overflow 行为。
4. UIRenderer 不再为帧槽常量依赖 FrameResourceManager，不为 DrawerBlock 指针引入完整定义；Basic 不再直接引入完整 UITheme/Font。
5. Editor 公共辅助头保留接口和需要的辅助类完整定义，低频工厂/样式/布局实现只存在于 CPP。
6. 小型模板与旧文档实现依赖收敛；实际消费者迁移到窄头，静态 include 图和规则体现结果。原 47 条边界无回归，新增规则全部通过或有明确、可审计的既有异常说明。

## Relevant Files

路径相对于仓库；以下 `Engine/Inc`、`Engine/Src` 与 `Editor/Inc`、`Editor/Src` 为根。新路径是本计划的设计选择，可按已有实际命名规则等价调整，但必须记录原因，不新增万能头。

| 阶段 | 现有重点文件 | 新增/复用 |
|---|---|---|
| M1 | Render/Buffer.h, MaterialDrawState.h, Shader.h, Material.h, CoreType.h, TextureTypes.h, VertexInputLayout.h；Assets/AssetRegistry.h, AssetHandle.h, AssetResidency.h；Src/Render/Buffer.cpp, Shader.cpp, Material.cpp | Render/BufferDataTypes.h；Assets/AssetRegistryLifetime.h；复用 SamplerTypes/TextureTypes |
| M2 | Render/GraphicsPipelineStateObject.h/.cpp, CommandBuffer.h/.cpp, PipelineState.h, PsoKey.h, RenderingStates.h, CoreType.h；Render/ImageCapture/ImageCaptureTypes.h；Render/FrameDebugger/FrameCaptureTypes.h, FrameCaptureReason.h；RHI/DX12/D3DCommandBuffer.h/.cpp | Render/PsoRuntimeTypes.h, CommandRecordingContext.h；Render/FrameDebugger/CapturePassMetadata.h；ShaderVariantHash 放入稳定窄合同（优先已有 CoreType/独立已有 Shader 类型头） |
| M3 | UI/UIRenderer.h/.cpp, DrawerBlock.h, Basic.h/.cpp, UI/Style/UIStyleBasic.h, UITheme.h, UIStyles.h；Render/Font.h, FontRasterCache.h, Font.cpp, FontRasterLayout.cpp；Render/FrameResourceConstants.h | Render/TextLayoutTypes.h；复用 UIStyleBasic、FrameResourceConstants |
| M4 | Editor/Inc/Inspector/ComponentEditorHelpers.h；所有 Inspector 及辅助 UI 消费者 | Editor/Src/Inspector/ComponentEditorHelpers.cpp |
| M5 | Framework/Math/Quaternion.h, Vector.hpp；Scene/Scene.h；Render/LightTransport/CpuTraceScene.h；Animation/AnimationEvent.h；Assets/AssetDocument.h/.cpp；实际 CMake / AHT / 边界规则 / 架构文档 | 复用 VectorFormatDetail::FormatVector4；现有静态工具及优化记录 |

## Milestones

| ID | 目标 | 优先级 | 独立验收 |
|---|---|---|---|
| M1 | Shader / Material / Buffer 合同 | P0 | 数据版本唯一、资源与资产管理依赖窄化、热路径保留 |
| M2 | 命令录制与 PSO 依赖解耦 | P0 | Context 及捕获值完整、管理器边切断、缓存协议不变 |
| M3 | UI 公共头治理 | P0 | 帧槽/主题/字体依赖窄化、所有权与绘制接口不变 |
| M4 | Editor Inspector 低频实现外移 | P1 | 函数唯一实现、辅助类完整、目标归属正确 |
| M5 | 小型优化及最终静态审计 | P1 | 输出契约、span、反射与边界规则通过，记录完整 |


## Global Rules

按 M1→M5 逐阶段静态验收后自动推进；禁止构建、链接、编译器语法检查及运行测试。保留启动时 dirty workspace。

## Known Follow-ups


独立任务，不在本轮执行：

- 同配置、重复 Rebuild 及无插桩基线；对比 FE/BE、模板实例、真实主编译墙钟、TU 收尾及路径失效。8 分钟目标仍需减少 45.331 秒墙钟；若仅 CL 改善且其余不变，约需 10.2% 的 Engine/Editor CL 降幅，仅为敏感性估计。
- 增量触头/修改实验：CommandRecordingContext、Shader、Material、Basic、UIRenderer、ComponentEditorHelpers、单个组件族以及普通 CPP；关注日常迭代而非单纯 Rebuild。
- AssetResidencyControl / PageMgr 私有状态隔离，先评估 Pin 热路径、原子内存序、allocator shutdown、跨 DLL owner 与元数据契约。
- Buffer/Texture 默认名称格式化，保留调用时求值、TU 局部计数与递增语义，若需统一编号另立行为变更任务。
- Shader/ComputeShader、AssetDocument、Type/Meta 更深层拆分，只根据新热点决定；Lua generator 及 MSBuild 项目并行单独实验，不能叠加 `/m`/`/MP` 而不测资源争用。稳定 STL `<set>` PCH 候选同样留待独立实测。
- 后续完整 Engine/Editor/Player/Smoke 构建、反射及 Lua 兼容、旧资产读写、PSO/FrameDebugger、UI 字体/主题/缓存、跨帧资源生命周期回归。


## Resume Protocol

先读取 README.md、progress.md 和当前 milestone 文件，再核对实际 diff 与任务产物。

## Outcomes

M1–M5 静态验收通过；执行证据与未执行的构建/运行/性能边界见 progress.md。性能工程笔记见 `Doc/performance/2026/2026-12-15-render-ui-build-dependencies.md`。
