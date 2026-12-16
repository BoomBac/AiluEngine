### M5 — 小型优化及最终静态验收

#### M5.1 Quaternion 格式化复用

- `Framework/Math/Quaternion.h:120–123` 的 `Quaternion::ToString(int precision = 2) const` 直接调用 `std::format("{:.{}f},{:.{}f},{:.{}f},{:.{}f}", x, precision, y, precision, z, precision, w, precision)`。
- 已有 `VectorFormatDetail::FormatVector4(float,float,float,float,int)` 声明（Vector.hpp）和独立 VectorFormat.cpp；先在真实仓库核对 helper 定义与 Math-only/Engine 双目标导入导出（`AILU_VECTOR_FORMAT_EXPORTS`）。若格式完全一致，直接复用：

```cpp
std::string ToString(int precision = 2) const
{
    return VectorFormatDetail::FormatVector4(x, y, z, w, precision);
}
```

- 保留 x/y/z/w 顺序、逗号、无括号、默认精度、自定义精度、负零/NaN/Inf 与错误精度的原行为。保留泛型 Vector 和 Quaternion 算术 inline，不改 FromString。若 helper 输出不等价或无法核对导出归属，不能盲用；记录 blocker 并停止 M5 验收，等待补齐源码或在原有格式化设施内提出最小等价方案。
- 不把 9.668s 模板族全部归因于 Quaternion；本轮不测量实际收益。

#### M5.2 显式 span 构造

- `Scene/Scene.h::GetBVHNodes()`：`return {_tlas_nodes.data(), _tlas_nodes.size()};`。
- `Render/LightTransport/CpuTraceScene.h::BvhNodes()`：使用 `_bvh_nodes.data()/size()`；同时检查相邻 Triangles/Materials/Lights/Textures/ReorderedIndices 的同类 vector→span 隐式构造，仅在同一借用语义下替换。
- `Animation/AnimationEvent.h::Events()`：`return {_events.data(), _events.size()};`。
- 保留返回 `std::span<const T>`、const/noexcept、空数组行为、借用生命周期及失效规则。禁止拷贝数据、创建临时容器或延长借用；不扩大为全仓库机械替换。

#### M5.3 资产文档的光源迁移实现

- `Assets/AssetDocument.h` 的 `SceneLightComponentDocument`（约 716 行起）三个普通方法：`ApplyTo(ECS::LightComponent&) const`、`ApplyLightTo(ECS::LightComponent&) const`、`CaptureFrom(const ECS::LightComponent&)`（约 729/805/812 行）。头内保留原声明，在 AssetDocument.cpp 原样定义。
- 保留所有旧字段兼容、StaticEnum/Enum 字符串解析、缺省值、光源/阴影参数转换和 Capture/Apply 顺序；不更改序列化 schema、反射字段或资产版本。
- 核对 AssetDocument.h 剩余 Type/Enum/Meta 和反射宏的实际要求；只有不存在完整类型需求时才移除 Type.h 直接 include，AssetDocument.cpp 显式 include。其余组件族、文档按值字段及生成定义保留，不进行 AssetDocument 按族拆分。

#### M5.4 静态边界规则与最终检查

- 复用现有静态工具，增加以下契约（路径按实际新增文件适配）：
  1. BufferDataTypes 不可达 Buffer、Material、Shader、PSO manager；MaterialDrawState 不经新合同传播 Buffer。
  2. AssetRegistryLifetime 不可达 AssetRegistry/AssetSystem；Material 不直接包含 AssetRegistry/Allocator（确需 Allocator 完整类型时先解决 M1，不用静默忽略）。
  3. CommandRecordingContext 不可达 GraphicsPipelineStateObject/Shader；CommandBuffer 不直接引入完整 PSO 管理器；CapturePassMetadata 不可达完整 FrameCaptureTypes，ImageCaptureTypes 不直接包含 Texture。
  4. UIRenderer 不直接包含 FrameResource/DrawerBlock；TextLayoutTypes 不可达 Font/FontRasterCache；Basic 不直接包含 UITheme/Font。
  5. 保留组件拆分、GPU Registry、ShaderNameRegistry、ShaderBindingLayout、Type、CpuPayload、RenderTexturePool 等原规则；禁止新增第一方 include 环。
- 规则区分直接/传递依赖，采用真实 include 路径，区分 `Render/Buffer.h` 与 `RHI/Types/Buffer.h` 等同名文件。现有 111 个未解析 quoted include 记录为基线缺口，不伪装为已解析；新增未解析项必须定位并解释。对真实必要依赖如有偏离目标，不能弱化规则或隐瞒，只能记录具体类型、影响及待决事项。
- 检查新增 CPP 的 target/CMake 归属，确认 source glob 或显式清单按项目实际规则处理；检查 AILU_API、Math-only 格式化符号、inline → CPP 的 ODR、跨 DLL 调用、生成输入及生成 include。
- 对改动头建立“删除 include → 替代合同/前向声明 → 完整消费者清单”记录。检查 header/inl、generated、CPP、条件编译及外部 SDK 使用；不依赖本地 PCH 假装头自包含。
- 静态比较关键字段、枚举、默认参数、函数体、memory order、缓存容量、owner/ref/fence 协议；新增/迁移定义保持唯一。执行 `git diff --check` 或仓库已有等效静态检查，核对 diff 不含无关重构。
- 如反射行号或输入变化，使用已有工具正常生成；若没有可独立运行工具，记录受影响生成单元及待验证清单，将相关验收标记未通过，不编译生成器、不手工修补。不运行任何构建。

#### M5 Acceptance Criteria

- [x] Quaternion helper 的输出与跨目标归属已静态核对，或存在明确 blocker（有 blocker 不可标记该阶段通过）。
- [x] BVH/AnimationEvent span 显式构造、借用生命周期和签名不变。
- [x] 三个光源文档方法原样外移，旧资产和反射字段未改变；Type 依赖去留有源码证据。
- [x] 所有 M1–M4 验收结果复核通过，原规则及新增规则实际执行结果记录，新增不可解析 include/依赖环已解决或明确阻断。
- [x] 新 CPP 与生成输入归属、完整类型、ODR、DLL 导出、差异范围静态审计完成；优化记录完整；未执行禁止的构建或运行操作。

