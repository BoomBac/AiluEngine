# Contract H — Public RHI API Draft（M5 冻结版本前的讨论稿）

> M15 contract review / 2026-11-03 (D107): 本文件保留为历史API讨论草案，不是最终头文件/错误模型。实际源码归属与保留adapter见 `type-inventory.md`、`migration-map.md` 和 `../migration_summary.md`；M15验收以progress和ValidationReport为准。

> **非可直接编译的补丁**：这是建议的公共 API 数据形状，故意省略项目既有的 `Result<T>`、位标记操作符、Handle Registry、`Ref<T>` 容器实现及 CMake 接线。M5 必须与当前代码仓库集成后冻结最终名字与默认值，严禁一次复制整段覆盖现有类。示例成员 `_snake_case`，函数 PascalCase，静态 `s_snake_case`，常量 `kCamelCase`。格式控制在 160 列。

## 1. Format 与内存布局（M5）

```cpp
namespace Ailu::RHI
{
    enum class EPixelFormat : u16
    {
        kUnknown,
        kR8Unorm, kRG8Unorm, kRGBA8Unorm, kRGBA8UnormSrgb, kBGRA8Unorm, kBGRA8UnormSrgb,
        kR16Float, kRG16Float, kRGBA16Float, kR32Float, kRG32Float, kRGBA32Float,
        kR32Uint, kRG32Uint, kRGBA32Uint, kR32Sint, kR11G11B10Float, kRGB10A2Unorm,
        kD16Unorm, kD24UnormS8Uint, kD32Float, kD32FloatS8Uint,
        kBC1Unorm, kBC1UnormSrgb, kBC3Unorm, kBC3UnormSrgb, kBC4Unorm, kBC5Unorm,
        kBC6HUFloat, kBC7Unorm, kBC7UnormSrgb
    };

    enum class EFormatAspect : u8 { kNone = 0, kColor = 1 << 0, kDepth = 1 << 1, kStencil = 1 << 2 };
    enum class EFormatClass : u8 { kUnknown, kUnorm, kSnorm, kUint, kSint, kFloat, kDepth, kDepthStencil, kCompressed };

    struct FormatInfo
    {
        u8 _block_width = 1;
        u8 _block_height = 1;
        u8 _bytes_per_block = 0;
        u8 _channel_count = 0;
        EFormatAspect _aspects = EFormatAspect::kNone;
        EFormatClass _format_class = EFormatClass::kUnknown;
        EPixelFormat _linear_pair = EPixelFormat::kUnknown;
        u16 _compatibility_family = 0;
    };

    const FormatInfo &GetFormatInfo(EPixelFormat format);
    bool AreViewFormatsCompatible(EPixelFormat resource_format, EPixelFormat view_format, EFormatAspect aspect);
}
```

这里列的是**起始示例集**，不是完整格式表：M5 必须在真实源码 inventory 后纳入现用 `EALGFormat` 的全部活跃格式（包括 Snorm/Sint/Uint、BC2 等），并明确仅归档的 legacy 值。`FormatInfo` 只说明逻辑布局；**FormatCapabilities 由 Device Query 实现**。Depth 资源的 typeless 实现格式不属于 public enum 语义。

## 2. Resource / View（M7–M9）

```cpp
namespace Ailu::RHI
{
    enum class ETextureDimension : u8 { kTex1D, kTex2D, kTex3D };
    enum class ETextureUsage : u32
    {
        kNone = 0, kSampled = 1u << 0, kStorage = 1u << 1, kColorAttachment = 1u << 2,
        kDepthStencilAttachment = 1u << 3, kCopySrc = 1u << 4, kCopyDst = 1u << 5
    };
    enum class EBufferUsage : u32
    {
        kNone = 0, kVertex = 1u << 0, kIndex = 1u << 1, kUniform = 1u << 2, kStorage = 1u << 3,
        kIndirect = 1u << 4, kCopySrc = 1u << 5, kCopyDst = 1u << 6, kAccelerationStructure = 1u << 7
    };
    enum class EMemoryUsage : u8 { kGpuOnly, kCpuUpload, kCpuReadback };
    enum class ETextureViewType : u8 { kSampled, kStorage, kColorAttachment, kDepthStencilAttachment };
    enum class ETextureViewDimension : u8 { kAuto, kTex1D, kTex1DArray, kTex2D, kTex2DArray, kTex3D, kCube, kCubeArray };
    enum class EBufferViewType : u8 { kUniform, kStructured, kRaw, kTyped, kVertex, kIndex };

    struct Extent3D { u32 _width = 1; u32 _height = 1; u32 _depth = 1; };

    struct TextureDesc
    {
        ETextureDimension _dimension = ETextureDimension::kTex2D;
        EPixelFormat _format = EPixelFormat::kUnknown;
        ETextureUsage _usage = ETextureUsage::kSampled;
        Extent3D _extent;
        u32 _mip_levels = 1;
        u32 _array_layers = 1;
        u32 _sample_count = 1;
        bool _cube_compatible = false;
        // 可变 view format 用独立 small vector/声明集合管理，具体存储方式 M5/M7 冻结。
    };

    struct BufferDesc
    {
        u64 _size = 0;
        EBufferUsage _usage = EBufferUsage::kNone;
        EMemoryUsage _memory = EMemoryUsage::kGpuOnly;
    };

    struct TextureSubresourceRange
    {
        EFormatAspect _aspects = EFormatAspect::kColor;
        u32 _base_mip = 0;
        u32 _mip_count = 1;
        u32 _base_array_layer = 0;
        u32 _array_layer_count = 1;
    };

    struct TextureViewDesc
    {
        ETextureViewType _type = ETextureViewType::kSampled;
        ETextureViewDimension _dimension = ETextureViewDimension::kAuto;
        EPixelFormat _format = EPixelFormat::kUnknown; // Unknown: 与资源相容的默认 typed view format
        TextureSubresourceRange _range;
        u32 _base_w_slice = 0; // 仅 3D 的合法 RTV/UAV 访问
        u32 _w_slice_count = 0; // 0: 不指定 W Slice 窗口；不等于 Subresource 数量
    };

    struct BufferViewDesc
    {
        EBufferViewType _type = EBufferViewType::kStructured;
        u64 _offset_bytes = 0;
        u64 _size_bytes = 0; // 0: 从 offset 到末尾；Normalize 后必须为实际合法长度
        u32 _stride_bytes = 0;
        EPixelFormat _format = EPixelFormat::kUnknown;
        // 若为 Append/Consume，CounterBuffer 由绑定对象关联，而非把额外资源偷偷装进 BufferDesc。
    };
}
```

**重要的边界**：`_cube_compatible` 仅影响能否创建 Cube View；Cube 在资源维度上属于 2D Array（layer 数应为 6 的倍数）。`TextureSubresourceRange` 描述 mip/array/aspect，不能把 Texture3D 的 W Slice 当作独立 subresource。`TextureDesc` 中**没有** `_scale_w/_scale_h/_load/_store/_clear_color/_is_readable`。

## 3. Sampler（M6）

```cpp
namespace Ailu::RHI
{
    enum class EFilter : u8 { kNearest, kLinear };
    enum class EMipmapFilter : u8 { kNearest, kLinear };
    enum class EAddressMode : u8 { kRepeat, kMirror, kClamp, kBorder, kMirrorOnce };
    enum class ECompareFunc : u8 { kNever, kLess, kLessEqual, kEqual, kGreater, kGreaterEqual, kNotEqual, kAlways };
    enum class ESamplerReduction : u8 { kStandard, kMinimum, kMaximum };

    struct SamplerDesc
    {
        EFilter _min_filter = EFilter::kLinear;
        EFilter _mag_filter = EFilter::kLinear;
        EMipmapFilter _mip_filter = EMipmapFilter::kLinear;
        EAddressMode _address_u = EAddressMode::kRepeat;
        EAddressMode _address_v = EAddressMode::kRepeat;
        EAddressMode _address_w = EAddressMode::kRepeat;
        ESamplerReduction _reduction = ESamplerReduction::kStandard;
        bool _compare_enabled = false;
        ECompareFunc _compare_func = ECompareFunc::kAlways;
        u32 _max_anisotropy = 1;
        f32 _mip_lod_bias = 0.0f;
        f32 _min_lod = 0.0f;
        f32 _max_lod = 3.402823466e+38f;
        float _border_color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    };
}
```

`EMipmapFilter::kNone` 是否需要独立表达、Comparison vs Minimum/Maximum 是否互斥、D3D12 允许的 BorderColor 范围，必须在 M6 根据原始 native 行为、使用场景和 DeviceCaps 冻结，不凭猜测开放不可映射的组合。

## 4. Pipeline/Binding（M10–M11）

```cpp
namespace Ailu::RHI
{
    enum class EShaderStage : u32
    {
        kNone = 0, kVertex = 1u << 0, kPixel = 1u << 1, kCompute = 1u << 2, kGeometry = 1u << 3,
        kHull = 1u << 4, kDomain = 1u << 5, kMesh = 1u << 6, kAmplification = 1u << 7,
        kRayGen = 1u << 8, kClosestHit = 1u << 9, kAnyHit = 1u << 10, kMiss = 1u << 11
    };
    enum class EBindingType : u8 { kUniformBuffer, kStorageBuffer, kSampledTexture, kStorageTexture, kSampler, kAccelerationStructure };
    enum class EPrimitiveTopology : u8 { kPointList, kLineList, kLineStrip, kTriangleList, kTriangleStrip, kPatchList };
    enum class ECullMode : u8 { kNone, kFront, kBack };
    enum class EFrontFace : u8 { kClockwise, kCounterClockwise };
    enum class EFillMode : u8 { kSolid, kWireframe };
    enum class EBlendOp : u8 { kAdd, kSubtract, kReverseSubtract, kMin, kMax };
    enum class EBlendFactor : u8
    {
        kZero, kOne, kSrcColor, kOneMinusSrcColor, kDstColor, kOneMinusDstColor, kSrcAlpha, kOneMinusSrcAlpha,
        kDstAlpha, kOneMinusDstAlpha, kConstant, kOneMinusConstant, kSrcAlphaSaturate
    };
    enum class EStencilOp : u8 { kKeep, kZero, kReplace, kInvert, kIncrementClamp, kDecrementClamp, kIncrementWrap, kDecrementWrap };
    enum class EVertexStepRate : u8 { kPerVertex, kPerInstance };

    struct BindingSlotDesc
    {
        u32 _set = 0;
        u32 _binding = 0;
        EBindingType _type = EBindingType::kSampledTexture;
        EShaderStage _visibility = EShaderStage::kPixel;
        u32 _array_count = 1;
    };
    // BindingLayoutDesc / BindingSetDesc 引用 BindingSlotDesc 列表或资源视图句柄；非 GPU 热路径分配。

    struct StencilFaceDesc
    {
        ECompareFunc _compare = ECompareFunc::kAlways;
        EStencilOp _fail = EStencilOp::kKeep;
        EStencilOp _depth_fail = EStencilOp::kKeep;
        EStencilOp _pass = EStencilOp::kKeep;
    };

    struct DepthStencilDesc
    {
        bool _depth_test = true;
        bool _depth_write = true;
        ECompareFunc _depth_compare = ECompareFunc::kLessEqual;
        bool _stencil_test = false;
        u8 _stencil_read_mask = 0xff;
        u8 _stencil_write_mask = 0xff;
        StencilFaceDesc _front;
        StencilFaceDesc _back;
    };

    struct BlendAttachmentDesc
    {
        bool _enabled = false;
        EBlendFactor _src_color = EBlendFactor::kOne;
        EBlendFactor _dst_color = EBlendFactor::kZero;
        EBlendOp _color_op = EBlendOp::kAdd;
        EBlendFactor _src_alpha = EBlendFactor::kOne;
        EBlendFactor _dst_alpha = EBlendFactor::kZero;
        EBlendOp _alpha_op = EBlendOp::kAdd;
        u8 _write_mask = 0x0f;
    };

    struct RasterizerDesc
    {
        ECullMode _cull = ECullMode::kBack;
        EFrontFace _front_face = EFrontFace::kCounterClockwise;
        EFillMode _fill = EFillMode::kSolid;
        i32 _depth_bias = 0;
        f32 _depth_bias_clamp = 0.0f;
        f32 _slope_scaled_depth_bias = 0.0f;
        bool _depth_clip = true;
    };
}
```

**注意**：上述 DepthStencil 与 Rasterizer 默认值属于**形状示例**，必须在 M11 对齐引擎实际的 reversed-Z / Shader pass 默认值；不可直接用它改变渲染结果。`GraphicsPipelineDesc` 的关键字段应包括 Shader handles/revision、layout、InputLayout、Topology、Raster、Depth、每 MRT Blend、formats、sample count、dynamic-state 约束；应由现有 PSO Request/Key 适配，禁止重新造另一套完整 Cache。

## 5. Access / Attachment / Device（M12–M13）

```cpp
namespace Ailu::RHI
{
    enum class EQueueType : u8 { kGraphics, kCompute, kCopy };
    enum class EAccessType : u32
    {
        kNone = 0, kShaderRead = 1u << 0, kShaderWrite = 1u << 1, kColorAttachmentRead = 1u << 2,
        kColorAttachmentWrite = 1u << 3, kDepthStencilRead = 1u << 4, kDepthStencilWrite = 1u << 5,
        kCopyRead = 1u << 6, kCopyWrite = 1u << 7, kVertexRead = 1u << 8, kIndexRead = 1u << 9,
        kIndirectRead = 1u << 10, kAccelerationStructureRead = 1u << 11, kAccelerationStructureWrite = 1u << 12
    };
    enum class ELoadOp : u8 { kLoad, kClear, kDontCare };
    enum class EStoreOp : u8 { kStore, kDontCare };
    struct ColorClearValue { f32 _rgba[4] = {0.0f, 0.0f, 0.0f, 0.0f}; };
    struct DepthStencilClearValue { f32 _depth = 1.0f; u32 _stencil = 0; };
    struct Viewport { f32 _x = 0.0f; f32 _y = 0.0f; f32 _width = 0.0f; f32 _height = 0.0f; f32 _min_depth = 0.0f; f32 _max_depth = 1.0f; };
    struct Rect2D { i32 _x = 0; i32 _y = 0; u32 _width = 0; u32 _height = 0; };

    // Device 负责创建/查询 Capability，Queue 负责提交/Fence，Swapchain 负责 Present/Resize/Backbuffers。
    // RenderGraph 通过 AccessDesc 和 AttachmentDesc 使用上述资源句柄，不持有 native DX12 指针。
}
```

`EPipelineStage`、`ResourceAccessDesc`、`RenderPassAttachmentDesc` 与 `GraphicsPipelineDesc` 需要 M12 在和现有 StateTracker/Command Buffer 对齐后才能冻结字段。重要的是**不把 D3D12_RESOURCE_STATES 的数值直接复制到 Public Enum**。

## 6. 公共 API 的最小形状

```cpp
namespace Ailu::RHI
{
    // 使用现有 GpuResourceRegistry 的 index+generation，而非发明第二个 Registry。
    struct TextureHandle { u32 _index = 0; u32 _generation = 0; };
    struct BufferHandle { u32 _index = 0; u32 _generation = 0; };
    struct SamplerHandle { u32 _index = 0; u32 _generation = 0; };
    struct TextureViewHandle { u32 _index = 0; u32 _generation = 0; };
    struct BufferViewHandle { u32 _index = 0; u32 _generation = 0; };

    class RHIDevice
    {
    public:
        virtual ~RHIDevice() = default;
        virtual TextureHandle CreateTexture(const TextureDesc &desc, const char *debug_name) = 0;
        virtual BufferHandle CreateBuffer(const BufferDesc &desc, const char *debug_name) = 0;
        virtual SamplerHandle GetOrCreateSampler(const SamplerDesc &desc) = 0;
        virtual TextureViewHandle GetOrCreateTextureView(TextureHandle texture, const TextureViewDesc &desc) = 0;
        virtual BufferViewHandle GetOrCreateBufferView(BufferHandle buffer, const BufferViewDesc &desc) = 0;
        // QueryFormatCapabilities / QueryDeviceCapabilities / GetQueue / NativeInterop 另行设计。
        // 所有 Create 失败必须有 Result/Status/诊断信息：上述返回类型仅用于展示句法形态。
    };
}
```

不要因为草案有五种 Handle 就立即构造五套管理器；`Sampler/View` 可以复用缓存/引用对象，真正 API 选择在 M9/M13 验证后冻结。热路径可用非虚 facade 或按 backend 静态转发，取决于实际 profiling；无需为了“没有虚调用”重写全部接口。

## 7. 阶段使用规则 / Acceptance

- M5 审核 Format + CommonTypes；M6 审核 Sampler；M7–9 审核 Resource/View；M10–11 审核 Binding/Pipeline；M12–13 审核 Access/Device。
- 所有公共 Desc 有 Validate、Normalize、CanonicalHash、CanonicalEqual；反射/序列化字段版本受控；对 invalid组合返回明确失败。
- 旧 API 的默认行为优先保持，任何字段默认值变化都必须有 A/B 场景和 Decision Log。
- 验收条件仍以各 `mX-*.md` 和 `contracts/validation-matrix.md` 为准。该草案**不能代替阶段测试**。
