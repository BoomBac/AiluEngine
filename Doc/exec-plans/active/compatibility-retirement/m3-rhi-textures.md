# M3　用显式物理描述替换 Render 旧纹理描述

**目标**：迁移所有生产者和消费者后删除 `Render::TextureDesc`、`LegacyTexture.h` 及其转换、哈希包装。此阶段暂留 M4 的格式转换，沿用现有资产与 artifact 格式。M2 通过后实施。

## 当前边界

[LegacyTexture.h](../../../../Engine/Inc/Render/LegacyTexture.h) 是活跃的转换入口。[FrameResource](../../../../Engine/Inc/Render/FrameResource.h) 和 [RenderGraph](../../../../Engine/Inc/Render/RenderGraph/RenderGraph.h) 的池接收旧描述，哈希／相等比较**已经**经转换使用规范化的物理 key。[临时 RT 池](../../../../Engine/Src/Render/Texture.cpp)也使用规范化描述。应移除重复表示与转换，保留现有复用和退役条件。

| 旧调用的可观察语义 | 硬切后的表达位置 |
| --- | --- |
| 普通 sampled 纹理 `mip_num > 1` 表示完整链，0 表示单级；带显式导入 layout 的纹理可只有部分 mip | 创建者填入实际 mip 数；有源像素的导入路径按实际 subresource 列表传递，不能自动补满 |
| RenderTexture 传入明确的 mip 数；旧 CubeArray 包装产生单 mip；普通 2D 忽略零 array size，显式数组要求非零 | 单张、数组、立方体分别给出实际 layer 数与 mip 数；立方体按面数表达 |
| Graph 可按视口尺寸指定相对范围，物理设备需要绝对尺寸 | [RelativeExtent](../../../../Engine/Inc/Render/RenderGraph/RelativeExtent.h) 在 Graph 入口解析；[RHI 描述](../../../../Engine/Inc/RHI/Types/Texture.h)只保存绝对 extent、维度、format、usage、layers、mips、samples 等物理参数 |
| attachment load／store／clear 和 CPU 可读、调试名称属于每次使用的元数据 | 元数据随 pass 或 lease 传递，复用时更新；保持物理 key、资源状态、视图与 fence 关系 |

## 实施顺序

1. 以 `ToRhiTextureDesc`、`RequireRhiTextureDesc`、`ToAttachmentDesc`、`LegacyTexturePoolHasher/Equal` 及旧类型的声明和调用建立清单；覆盖 Editor 预览、普通纹理、RenderTexture、FrameResource、Graph transient/import、上传和读回。为隐式参数保存新旧规范化描述的对照。
2. 先迁创建者和 [Graph 资源节点](../../../../Engine/Src/Render/RenderGraph/RenderGraph.cpp)，再迁池、DX12 包装和只查看描述符的消费者。沿用现有 RHI 校验与 canonical hash/equality；继续区分 sRGB 作者意图和实际 physical/view format。
3. 在同一验收阶段移除旧 DTO、包装重载、转换头和测试中的旧构造方式。外部 C++ 客户端切换成显式描述后重编。保留 GPU 未完成时禁止复用、resize 时旧视图／command 引用正常退役等约束。[RHI 现行规则](../../../architecture/rhi-dx12.md)

## Acceptance Criteria

- 类型／池 CPU 用例覆盖层数、mip、尺寸溢出、相对视口 resize、usage、attachment 与无效组合；新旧等价输入产生相同物理描述。原本不同的资源不会命中同一可复用项。
- 运行 [RhiValidation](../../../../Test/RhiValidation.cpp) 的 `TEXTURE-CPU`、`TEXTURE-POOL`、`TEXTURE-INTEGRATION` 及[历史纹理](../../../../Test/RhiHistoricalTextureValidation.h)相关用例。硬件支持的维度、BC、深度和 MSAA 路径核对真实读回、每个 mip／面及 fence 安全；不支持的组合检查拒绝诊断。
- 运行 `build-debug`，对代表性 Editor／Player 渲染路径保留同相机画面对照及数值结果。生产代码不再引用旧 Render 纹理 DTO 或桥接头；格式 ordinal 的剩余消费者逐项交给 [M4](m4-rhi-formats.md)。
