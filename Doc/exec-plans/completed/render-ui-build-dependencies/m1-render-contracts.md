### M1 — Shader / Material / Buffer 依赖治理

#### M1.1 提取 BufferDataTypes

现状：`Buffer.h:65–92` 定义 `FrameUploadAllocation`、`AllocPersistentUpload` 和 `BufferDataVersion`；`MaterialDrawState.h` 因多个快照按值持有 BufferDataVersion 包含整个 Buffer.h。

- 新增 `Render/BufferDataTypes.h`，在原 namespace `Ailu::Render` 原样迁移上述两个 struct。字段顺序及默认值保持：owner、cpu ptr、GPU handle、native page、offset、size、frame slot；版本包含 upload、generation、size、persistent flag。
- `NativeHandle` 按值必须包含其真实定义头；`GpuResource` 仅用于指针/Ref 时前向声明。`IsValid()` 保留 inline 及全部判断；`PinUploadOwner()` 保持现有导出和 CPP 实现。`AllocPersistentUpload` 声明若随合同迁移，保留原签名与唯一实现，不修改分配逻辑。
- `Buffer.h` 引入新合同，保留现有 API 可见性；`MaterialDrawState.h` 替换 Buffer include。检查其 `GpuResourceHandle`、`PipelineResource::AddiInfo`、Array、Vector、Ref 及其他按值数据的真实头，不把 PipelineState 无条件删除。
- 查找 `FrameUploadAllocation` / `BufferDataVersion` 消费者（FrameAllocator、持久上传、Material、GfxCommand、RHI、测试）；只需要值合同的迁到窄头，调用 Buffer API 者保留 Buffer.h。
- 不迁移实际 upload owner 获取实现，不改变 `_persistent_upload`、GPU fence、frame slot、native page 或快照的资源保活。

#### M1.2 收窄 Shader.h

- `ShaderGlobalResourceRegistry::SetTexture(ShaderPropertyId, Texture*)` 的函数体当前调用 `SetResource(property_id, texture)`，需要 Texture 的继承关系。在 Shader.cpp 增加原样非 inline 定义，保留 SetResource 的锁、计数及布局版本行为，检查该类本身非 `AILU_API` 时是否存在跨 DLL 直接调用；需要时只为外移符号增加最小导出，不能造成跨 DLL 链接缺口。
- 检查 Shader / ComputeShader 的全部声明、inline 方法与 `generated/Shader.gen.h`；确认无实际 MaterialDrawState 定义需求后移除其直接 include，使用 CoreType 中既有 ShaderResourceBindParams/ShaderResourceBinding。
- Shader 继承 GpuResource、持有 `RTHandle`/枚举/ShaderPass 等真实定义，显式 include GpuResource、TextureTypes、PipelineState、必要的 VertexInputLayout/BindingLayout 等。Texture、GPUBuffer、ConstantBuffer、RHICommandBuffer 等仅在合法场合前向声明，完整使用者显式 include。
- 保留 ShaderPass 按值的 raster/depth/blend、variant map、Ref 布局、资源快照、全局注册表、编译策略及所有 inline 热路径；不拆 Shader/ComputeShader 类，不改反射绑定。
- 移除 `Shader.h → Buffer.h/Texture.h/MaterialDrawState.h` 的非必要直接及传递依赖；若某条仍确需完整定义，给出具体符号与代码位置、最小处理方式。不能简单把这三条藏到另一个聚合头中。

#### M1.3 Material 资产及分配器合同

- 新增 `Assets/AssetRegistryLifetime.h`，原样迁移 `AssetRegistry.h:25–34` 的 `AssetRegistryLifetime`（friend AssetRegistry、AssetHandleBase，mutex read gate、owner 指针、atomic epoch、标准分配注释、AILU_API）。`PublicationEpoch()` 保持 acquire inline，禁止改变锁与关闭后的 handle 释放语义。AssetRegistry.h 引入新头；不要在 AssetHandle/AssetRegistryLifetime 间创建循环。
- Material.h 改用 `AssetHandle.h`、`AssetResidency.h`、`AssetRegistryLifetime.h`、真实 Guid / 容器依赖，移除完整 AssetRegistry 直接 include。Material.cpp 显式包含实际使用的 AssetRegistry。
- `Material::AssetReferenceVersion()` 和 `RefreshAssetReferences()` 保持原 inline 函数体（relaxed 本地版本、acquire epoch、相等 fast path），不得将版本检查改为每 draw 一次外部函数调用。
- 将 `Material::PropertyBlock::~PropertyBlock()` 原样外移到 Material.cpp，保留原访问控制、空指针判断和 `AL_FREE`；原类布局及 copy/move 语义不变，不改分配器。检查 `AL_ASSERT` 等仍需真实定义的位置，使用窄断言合同而非依赖 Allocator。仅在无其他完整定义需求后删除 Allocator.hpp 直接 include。
- Material 使用 BufferDataVersion、RTHandle、SamplerDesc、TextureSamplingSettings、ShaderPropertyInfo 等时逐项核实所属头；资源指针/Ref 前向声明，真实属性值布局保留。可行时删除完整 Buffer/Texture/Shader 直接 include；不得为达到零 include 而移动热路径或改变公开值合同。若 Shader 完整类型仍必需，记录精确原因，暂留，不扩展到 Shader/Material API 重构。

#### M1 Acceptance Criteria

- [x] 两个上传值类型各只有一个定义，`MaterialDrawState.h` 不直接或间接通过新增合同引入完整 Buffer.h；原 Buffer API 仍可用。
- [x] Shader 中继承转换已位于合法完整类型上下文；无无关 Buffer/Texture/MaterialDrawState 传播，任何保留依赖有具体说明和证据。
- [x] Material.h 不直接包含完整 AssetRegistry；Lifetime 窄头无反向依赖，热路径两个函数体及 memory order 与基线一致；PropertyBlock 析构仅一个定义，分配/释放语义不变。
- [x] 对所有受影响头、CPP、generated、条件分支做符号/完整类型/导出/直接 include 静态检查，记录图差异；原有边界通过。

