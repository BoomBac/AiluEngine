# AiluEngine RHI — 通用类型与底层架构全面重构 ExecPlan

> 2026-11-03 **性能补测完成：16轮有效，独立审查109/109 PASS；M0冻结比较113 PASS / 25 FAIL，FINAL-07实测FAIL，按D036延期优化。** 四组CPU/GPU队列耗时通过，descriptor/private commit及部分计数仍超限；见 [性能报告](performance_report.md)。本次没有生产优化，Engine/Editor不变，测试EXE修复独占捕获冲突后单独冻结。

> **版本**：2026-11-03 · v1 · **状态**：COMPLETE；M15 PASSED_KEY_CORRECTNESS（D114，本机剩余关键验收闭环）；M11/M12历史USER_RELEASED与D036性能延期保留；见 `ValidationReport.md`、`evidence/M15/rtx5070-validation.md`
> **源码基线**：`AiluEngine_Source(4).zip`（用户提供，2026-10-31）  
> **关联计划**：`AiluEngine_RHI_ExecPlan(1).zip`（2026-10-19）。保留其 M0–M4 的细节，原 M5/M6 映射到新 M13/M14。  
> **实施要求**：按 M0 → M15 顺序；**当前 Milestone 未 PASSED，禁止开始下一阶段**。

## Lightweight-agent 启动指令

> 阅读 `README.md` → `progress.md` → **仅当前** `mX-*.md` → 该文件指向的 `contracts/*.md` 和源码；先列本阶段实际 API 依赖与测试基线，再小步改动、编译、执行本阶段测试、提交验证证据。每完成一个子任务更新 `progress.md`；发现外部问题记为 Known Follow-ups，严禁顺手扩大范围。阶段验收未过或无 Windows 环境则保持 BLOCKED/IN_PROGRESS，不得写 PASSED。

## Purpose

将现有偏 DX12 的 Render/RHI 接口统一为**后端无关的类型、描述符、视图、管线、命令、同步与设备契约**，让 DX12 成为接口的一个实现而不是接口定义本身。优先简洁、可靠、可运行、可度量；最终减少重复类型、隐式状态和对 `D3D12_*`/`DXGI_*` 的公共头文件依赖。

## Scope

- GPU 公共类型：`EPixelFormat`、格式元数据/Capability、Texture/Buffer Usage、Memory、Extent、Subresource、Sampler、View、Shader Stage、Vertex Input、Raster/Depth/Stencil/Blend/Topology、Attachment/Pass、Binding、Command、Resource Access、Queue/Fence、Device 能力/Swapchain。
- 资源模型：`CreateResource` / `CreateView` 分离；Render 层资产对象与 RHI 物理资源分离；纹理的绝对大小与 RG 相对尺寸分离；资源 Desc 与 Pass Load/Store 分离。
- DX12 后端转换：`ToDxgiFormat`、`ToD3D12*` 仅在 `RHI/DX12`；统一校验与规范化；不允许格式或 View 的静默降级。
- 老接口的迁移适配、资源池 Hash 和等值、PSO Key/Artifact 版本、反射生成代码、Editor、RenderGraph、2D/3D、RayTracing、FSR/Streamline/OIDN、ImGui、Swapchain 验收。
- 原计划 M0–M4 正确性工作继续作为本轮**安全前置条件**。原计划 M5 对应新 M13；原计划 M6 对应新 M14–M15。

## Non-goals

- 本轮**不实现 Vulkan/Metal/DX11 后端**，但公共接口必须不依赖 DX12；可在纯 C++ 单元测试验证类型，后端差异通过 DeviceCapabilities/显式 unsupported 错误表达。
- 不重新设计高层材质、资产序列化、渲染算法、Shader 编译语言；仅为接口迁移修改必要接缝。
- 不同时更换 RenderGraph 调度算法、PSO 缓存系统、Command 双层录制结构；先适配已有实现。
- 不强制将所有资源改成值句柄、全局 Bindless、或新增上百个接口/抽象类；避免为了“跨平台”模拟 Vulkan 全部特性。
- 不把 D3D12 Enhanced Barriers / Sparse / External heap / Multi-GPU / Variable Rate Shading 的完整支持作为本轮前置验收；确需支持时先能力查询与保守适配。

## Architecture Constraints

1. **前台/后端边界**：`Engine/Inc/RHI/Types/`（建议新建）中禁止 include `d3d12.h`、`dxgiformat.h`、`wrl.h`；GPU 平台转换集中在 `Engine/Src/RHI/DX12/`。
2. **稳定契约优先**：公共 RHI 只表达与资源、View、采样、绑定、流水线及执行相关的稳定语义；Loader/Shader Asset、相机、视口伸缩、Clear 行为属于上层或 Pass。
3. **独立的四种概念**：Create Usage（允许能力） / View（格式和子资源范围） / Access（某次执行的读写） / Native State（后端屏障）；严禁混为一个 Flags。
4. **所有权不变**：沿用 `GpuResourceRegistry` Handle+Generation、Fence 退役、RenderGraph Logical/Physical Resource。为 View、Bindless 索引明确失效代数和引用归属，不引入平行的第二套资源生命期系统。
5. **兼容窗口**：每阶段增加轻薄 Adapter，关键路径迁移+测试通过后再删除旧接口。禁止全局机械替换并一次性删旧代码。
6. **类型规范**：类/函数 PascalCase；成员 `_snake_case`，静态成员 `s_snake_case`，编译期常量 `kCamelCase`；其余变量 `snake_case`。单行最大 160 列。新类型可使用 namespace `Ailu::RHI`，防止冲突 `Render::ETextureUsage`（材质语义）。
7. **Hash**：必须 Normalize→Validate→CanonicalEqual/CanonicalHash；Hash 冲突必须比较相等性；PSO 缓存与资源池都需要版本与设备匹配，禁用结构体原始内存哈希（padding/浮点/指针问题）。
8. **反射/生成器**：修改标注过 `AENUM/ASTRUCT/APROPERTY` 的结构要同步检查自动生成与反序列化，不手工修改 `.gen.h/.gen.cpp`；老字段读取保留版本化迁移路径。
9. **性能**：创建期验证允许，热路径避免无界哈希、无必要分配/虚调用，复用现有缓存；新增 CPU Cost 和 GPU 耗时基准，超阈值记录实测与调查线索，按第17条统一后续处理。
10. **DX12 实用性**：不设计无法映射的“理想化”语义；类型无法精确映射时 fail-fast 或显式 Capability 缺失，避免静默采用相近设置。
11. **测试与阻塞**：单元→DX12 debug layer→GPU Validation/PIX（适用时）→典型场景→长时压力→性能差分。没有证据不可标记完成。
12. **交付可恢复**：每次进度更新当前子任务、具体文件、命令、结果、Commit、Known Follow-ups；单个阶段失败，留在该阶段修复。
13. **构建验证**：按仓库规则使用 `cmake --build --preset build-debug`。后续修改不要求 Release 构建或 Release 测试，Release 结果不作为阶段验收门禁；仍须完成当前 Milestone 规定的适用测试和运行回归。
14. **Profiler 配置**：按用户 2026-10-31 最新要求，Debug preset 保持 `AILU_ENABLE_ENGINE_PROFILER=ON`，不再在采样后切 OFF 重编译；取代 D012 的恢复 OFF 要求。每组统计关闭对照仍通过运行时 `-NoStatistics` 执行，不切换编译配置。
15. **M1 历史验收**：用户在复测说明后明确同意标记通过，性能留待后续优化（D027）。M1以功能验证通过、剩余性能/进程内存指标接受延期的方式关闭；原冻结阈值、比较FAIL和环境限制保留。后续阶段现统一遵循第17条。
16. **M2 历史验收**：用户于2026-11-01明确同意M2标记通过，性能留待后续优化（D031）。原12项性能FAIL、冻结阈值、Resize尾部与Unity环境限制保留；不宣称性能问题已修复。后续阶段现统一遵循第17条。
17. **全局性能延期（D036）**：按用户2026-11-01要求，本计划当前及后续所有Milestone（包括最终收尾）的性能问题均不阻塞阶段验收或后续推进，之后统一处理，无需逐阶段再次申请性能延期。仍按阶段要求采样、比较并保留M0冻结阈值、实际PASS/FAIL、环境限制及Known Follow-ups；不将延期写成性能实测通过。CPU/GPU耗时、descriptor CPU及进程RSS/peak/private等性能指标适用此规则；已确认的资源泄漏、无界生命周期增长、Fence/ownership错误与功能回归仍属正确性门禁。此规则优先于本计划各contracts及mX文件中旧的性能阻塞表述；其他验收要求和每次只执行一个Milestone的规则不变。
18. **M8关键验收（D061）**：按本轮用户要求，仅进行关键正确性验收以加速迭代；BUF-01..10、Debug/GBV、必要生产回归、一次实际Editor/M0黄金图及恢复必须通过。本轮不重跑完整四组16轮性能矩阵，单次Editor采样不冒充冻结性能比较通过；历史阈值、FAIL和限制保留。此项只记录本轮M8实际验收范围，不自动授权进入M9。
19. **M9关键验收（D074）**：本轮仅实施 M9。VIEW-01..12、Debug/Player 编译、native Debug/GBV、生产回归、最终 View/Fence 与 mipgen 增量、单次实际 Editor/严格 M0 黄金图和恢复通过；性能完整矩阵未重跑，按 D036 保留。原 11 项矩阵 F992D48E 与最终 54577AEB DLL 的增量证据区分记录；不自动进入 M10。
20. **M10关键验收（D075/D079）**：本轮仅实施M10。公共类型149、最终Binding Debug/GBV各133/7GPU、PS UAV19/3GPU、真实mixed-library28、八项生产用例、完整Debug/Player/离线cook、实际Editor严格M0黄金图、真实RenderThread DXR/Compute/DXR12帧及恢复通过。最终83C5CABF DLL与早期07E8/740E和失败证据分开；完整性能矩阵未重跑，按D036保留，不自动进入M11。

21. **M11用户放行（D084）**：用户明确指示“放行M11，后续我自己测试”。M11 标记 PASSED（USER_RELEASED），剩余 Editor 运行/视觉验收、M0 黄金对照及相关场景回归由用户后续执行；已发现的天空管线状态冲突和原始证据缺失照实保留，不写成修复或实测通过。此决定仅关闭 M11，不改变后续阶段的验收规则，本轮不启动 M12。

22. **M12用户放行（D090）**：用户在确认剩余阻塞为光追验证后明确指示“放行”。M12标记PASSED（USER_RELEASED），ST-AS与真实ASBuild/DispatchRays同步（含Upload顶点版本、AS更新）保留为后续验证项；D089的BLOCKED汇总与严格ST FAIL原样保留，不写成实测通过。此决定仅关闭M12，不改变后续阶段的验收规则，本次不启动M13。

## Baseline（规划时静态源码审查，非当前执行状态）

| 源码位置 | 实际观察与风险 | 目标阶段 |
|---|---|---|
| `Engine/Inc/Render/AlgFormat.h` | `EALGFormat` 定义与 `#include "dxgiformat.h"` / `ConvertToDXGIFormat` 混放在 Render 公共头 | M5 |
| `Engine/Inc/Render/Texture.h` | `ETextureDimension/ETextureFormat/ERenderTargetFormat` 并存；`SamplerDesc` 位于 Texture.h，无比较采样字段；`TextureDesc` 混合尺寸缩放、资源使用、Clear、Load/Store | M5–M7 |
| `Engine/Src/RHI/DX12/DescriptorManager.cpp` | Sampler 映射固定 `ComparisonFunc = ALWAYS`，以 `GetSamplerIndex()` 向上暴露 DX12 堆索引；当前缓存容量 2048 | M6、M10 |
| `Engine/Inc/Render/Buffer.h` | `EGPUBufferTarget` 混合 Buffer 用途/解释；Buffer 默认多 SRV/UAV；`Hasher<BufferDesc>` 忘记接收 `CombineHashes` 返回值且遗漏 `_target` | M0、M8 |
| `Engine/Inc/Render/ResourcePool.h` | `THashableResourcePool` 根据 Hash 值选择资源，未二次比较完整 Key | M0、M8 |
| `Engine/Inc/Render/CoreType.h` | `EResourceState` 使用等同 DX12 的标志值；`EResourceUsage` 与创建 Usage 概念可能混淆 | M2、M12 |
| `Engine/Inc/RHI/DX12/D3DResource.h` | `FromALResState` 可直接 `static_cast<D3D12_RESOURCE_STATES>` | M12 |
| `Engine/Inc/Render/Texture.h`、`Engine/Inc/RHI/DX12/D3DTexture.h` | View 以重载和子资源编号定位，需规范化身份/拥有权/失效策略 | M9 |
| `Engine/Inc/Render/PipelineState.h`、`GraphicsPipelineStateObject.h` | 状态类型散布在 Render；PSO Request、Key、Cache 已存在，避免重复实现 | M11 |
| `Engine/Inc/Render/GraphicsContext.h` | 创建、提交、Shader 编译、Capture、Fence、Swapchain 混合 | M13 |
| `Engine/Inc/Render/RenderGraph/RenderGraph.h` | 已存在 RG 管理与编译框架，保留 DAG / Logical→Physical 及 Import/Export | M14 |

> 不要根据静态审查认定所有路径都出错。P0 Hash/Pool 缺陷可从源码确认；其余是接口设计及需要测试的迁移风险。

## Target Outcome

- 新增轻量的公共类型头模块（例如 `Format.h`、`Sampler.h`、`ResourceDesc.h`、`ResourceView.h`、`PipelineDesc.h`、`BindingDesc.h`、`CommandTypes.h`、`DeviceCaps.h`）。Render 业务侧不因引入这些头而间接引入 DXGI/D3D12。
- Texture/Buffer/Views/Sampler/PSO/Binding 按 **Desc→Normalize/Validate→Create/GetOrCreate→Handle→Fence Retire** 一致处理，所有非法组合有明确错误。
- Format 枚举格式族清楚、FormatInfo 元数据完整、DXGI 映射无静默默认、Depth/Stencil/Typeless、sRGB、BC 格式有明确兼容规则。
- Sampler 包含 min/mag/mip、比较采样、寻址、各向异性、LOD、边框颜色，映射精确；静态采样器与普通采样器缓存语义一致。
- Texture/Buffer 各自只描述物理资源；View 描述访问；Pass Attachment 描述 Clear/Load/Store；Memory 分离 Buffer Usage；Upload/Readback 受 Fence 约束。
- 不破坏当前多窗口、ImGui、RenderGraph、HDR/深度、Compute、RayTracing、Bindless、PSO Artifact 和后处理 SDK 路径；有 A/B 比对。
- 完成所有阶段后删除已废弃适配，基础类型表和回归脚本成为项目长期维护标准。

## Relevant Files

源代码路径（均相对仓库根 `AiluEngine/`）：

- `Engine/Inc/Render/{AlgFormat.h,Texture.h,Buffer.h,CoreType.h,PipelineState.h,GraphicsPipelineStateObject.h,GraphicsContext.h,CommandBuffer.h,GfxCommand.h,GpuResource.h,ResourcePool.h}`
- `Engine/Inc/Render/{Shader.h,Material.h,PsoKey.h,RenderGraph/RenderGraph.h}`
- `Engine/Inc/RHI/DX12/{D3DTexture.h,D3DBuffer.h,D3DResource.h,D3DResourceStateTracker.h,D3DQueueResourceStateTracker.h,DescriptorManager.h,D3DContext.h,D3DCommandBuffer.h,D3DGraphicsPipelineState.h,D3DSwapchain.h,D3DStaticSamplers.h}`
- `Engine/Src/RHI/DX12/{D3DTexture.cpp,D3DBuffer.cpp,DescriptorManager.cpp,D3DContext.cpp,D3DGraphicsPipelineState.cpp,D3DCommandBuffer.cpp}`
- `Engine/Src/Render/{Texture.cpp,Material.cpp}`；`Editor/`；`Engine/Inc/Render/generated/`；实际构建脚本与测试工程（由 M0 定位）。

## Milestones（严格串行）

| 顺序 | 文件 | 阶段交付 | 关键关口 |
|---|---|---|---|
| M0 | `m0-baseline-tests.md` | 原 M0 基线 + Buffer Hash/Pool P0 正确性 | 可重现+构建+Hash 碰撞测试 |
| M1 | `m1-descriptor-lifetime.md` | 原 M1 Descriptor Ring/Bindless Fence 生命周期 | 回绕/延迟/双缓无提前覆盖 |
| M2 | `m2-resource-state-correctness.md` | 原 M2 Barrier/subresource 正确性 | Barrier Oracle 全通过 |
| M3 | `m3-state-lifetime-submit.md` | 原 M3 状态记录退役与提交 | Churn 有界、性能有记录 |
| M4 | `m4-command-packet-safety.md` | 原 M4 Command Packet 生命周期 | Reset/Destroy 无泄漏/UB |
| M5 | `m5-common-types-format.md` | **无 DX12 依赖的公共类型与 Format 系统** | 纯头文件测试 + 格式映射矩阵 |
| M6 | `m6-sampler-contract.md` | SamplerDesc 完整模型与缓存 | 点/线性/各向异性/比较/边框验证 |
| M7 | `m7-texture-model.md` | TextureDesc 规范化+创建用途 | 多维度/mip/MSAA/深度资源验证 |
| M8 | `m8-buffer-model.md` | BufferDesc/Memory/Counter/Readback | Vertex/Index/UAV/Indirect 完整矩阵 |
| M9 | `m9-view-model.md` | TextureView/BufferView / Subresource | View cache/失效/兼容矩阵 |
| M10 | `m10-binding-layout.md` | Shader Binding、Layout/Set/Bindless | 反射一致性与全路径绑定回归 |
| M11 | `m11-pipeline-states.md` | Pipeline/Raster/Blend/Depth/VertexInput 通用类型 | PSO Key/Artifact/Shader 回归 |
| M12 | `m12-commands-sync.md` | 公共 Command / Access / Queue / Barrier 契约 | 多 List、多 Queue、Copy/Resolve 回归 |
| M13 | `m13-device-context.md` | Device/Caps/Context/Swapchain 简化 | 原 M5 BND 全部覆盖 |
| M14 | `m14-rendergraph-migration.md` | RG、Material/Asset、Editor/SDK 迁移 | 原 M6 RG 场景验证 |
| M15 | `m15-closure.md` | 全链路基准、旧 API 删除、文档收尾 | 所有验收证据+可回退清单 |

## API 详细草案

需要实际字段/枚举/Handle/Device 设计时，阅读 `contracts/api-sketch.md`；每阶段只审自己的部分，不将草案视为直接可编译的补丁。

## Current Milestone

`M15 PASSED_KEY_CORRECTNESS（D114，2026-11-03）；计划 COMPLETE，性能 FINAL-07 按 D036 延期，非性能实测通过`。剩余光追同步、同源干净构建、历史资产/严格M0黄金图、实际cooked Player自然退出及可恢复交付均有本机独立证据。319项审查通过；原失败、SDK OFF、Cloud质量与mipmap尾链边界保留。入口为 `ValidationReport.md`、`evidence/M15/rtx5070-validation.md` 和 F盘delivery manifest。计划止于M15。

## Progress

只在 `progress.md` 维护真实进度、结果、阻塞与提交记录。README 不写模拟的实施结果。

## Decision Log

- D114（2026-11-03）：本机319项独立证据审查通过，M15关键正确性关闭、计划COMPLETE并归档；D036与原始历史失败保留，未提交原dirty。

- 2026-10-31 D001：升级为全量 RHI 公共接口重构，不是只增补 Texture/Buffer 小阶段。
- D002：原 M0–M4 细节原样保留，作为迁移安全前置阶段；原 M5/M6 迁入 M13–M15。`archive/` 保存旧版入口原文用于核对，不要把归档当当前计划执行。
- D003：首先目标是稳健 DX12 + 公共类型不耦合，不引入第二后端实现作为验收依赖。
- D004：新类型暂拟在 `Ailu::RHI`，具体公共接口命名/头文件布局在 M5 自洽审查后冻结；不要与 `Render::ETextureUsage` 混用。
- D005：独立 Resource View / Render Attachment / Create Usage / Access Usage；API 映射不等价时返回显式错误。
- D006：先做兼容 Adapter 和 Golden Scene 回归，最后才移除 Legacy API。

## Surprises & Discoveries

- `EALGFormat` 仍有大量格式枚举，但实际 `ConvertToDXGIFormat` 是独立 switch，需明确支持/缺失/保留行为；仅枚举搬迁不能解决 Format 能力查询。
- `SamplerDesc` 已有缓存和 `GetSamplerIndex` 使用路径；问题不是“没有采样器”，而是 DX12 Descriptor 索引成为高层契约，缺比较采样和细粒度 filter 意图。
- 静态 `GpuResourceRegistry` 的代数与生命周期设施已存在，必须继续用；切勿重复实现第二套 Handle 管理。

## Validation

每个 Milestone 的测试 ID、具体命令、机器环境、日期、性能基线、实际数值记录在 `progress.md` 与 `evidence/MX/`（执行时新建）。禁止在未运行时写“已通过”。测试维度参见 `contracts/validation-matrix.md`。如果环境没有 Windows + DX12，允许完成纯类型单元测试，但 GPU 测试为 BLOCKED、阶段不能通过。

## Known Follow-ups

- M1/M2/M3及后续阶段的性能问题按D036汇总至 `progress.md`，之后统一优化/调查，不阻塞阶段推进；保留各阶段原阈值、实测失败与环境可比性说明。
- 可选的 Vulkan/Metal 实现；Advanced Barriers、Sparse、GPU Memory Alias、可变着色率完整 API、跨进程资源共享；均不属于本轮强制开发。
- Shader 编译编排、PSO 持久化缓存独立性能优化、RenderGraph Algorithm 调度优化应维持原项目边界，仅迁移接口契约。

## Outcomes

M15本机关键正确性验收完成，计划COMPLETE并归档。最终Engine A0EEAFD3、同源干净Engine19157A1F分版本留存，实际结果和已知后续以ValidationReport及progress顶部D114为准。原性能延期不等于性能实测通过。

## Resume Protocol

1. 读取 `README.md` → `progress.md` → Current Milestone 所对应文件 → 该文件指定的 `contracts` 文件，不加载全项目计划。
2. 核查工作树/HEAD/已有测试结果，先确认当前进度没有越界；只做当前 Milestone 的下一子任务。
3. 每个子任务做到 **代码 + 编译 + 测试 + evidence + progress 更新**；错误或不确定性先标记 BLOCKED/Decision Log，不跳过。
4. 阶段结束提交变化列表、性能差异、风险、回退点，并确认全部 Acceptance Criteria。只有 PASSED 才能更新 Current Milestone。
5. Context compaction 或交接时用 `progress.md` 的 Next Step 恢复，避免重新设计先前已冻结的公共合同。
6. 按D036区分性能延期与功能验收：纯性能FAIL不阻塞当前或后续阶段，也不要求重复批准；适用功能、正确性、构建和回归证据仍须齐全。

## Reference Designs（原则参考，非逐字照搬）

- NVRHI [Programming Guide](https://github.com/NVIDIA-RTX/NVRHI/blob/main/doc/ProgrammingGuide.md)：资源、View、Binding Layout/Set、Bindless、Staging 的清晰职责。
- Microsoft [D3D12 SRV](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_shader_resource_view_desc)：Typeless Resource 需要兼容的 Typed View。
- Khronos [Vulkan Format](https://docs.vulkan.org/spec/latest/chapters/formats.html)：Format Capability 由设备决定，不是只靠枚举。
- WebGPU [GPUTextureDescriptor](https://gpuweb.github.io/types/interfaces/GPUTextureDescriptor.html)：Resource Usage 与 ViewFormat 显式声明和兼容性检查。
