# M4　退役旧格式枚举及持久化 ordinal

**目标**：M3 通过后删除 `EALGFormat`、`ETextureFormat`、`ERenderTargetFormat` 和 `LegacyFormat` 双向桥。旧插件改用 typed API 并重编，旧 cooked 包重新生成；新运行时不根据历史 C++ 枚举数值恢复纹理。

## 当前影响面

- [LegacyFormat](../../../../Engine/Inc/Render/LegacyFormat.h)与[格式契约](../../../architecture/rhi-dx12.md)保留了 100 个 EALGFormat、50 个 ETextureFormat、12 个 ERenderTargetFormat 名称／数值。并非每个旧值都能作为可创建纹理的公开 typed format。Unknown 在 PSO 中可表示缺少 attachment，在纹理创建中应拒绝。
- [TextureArtifact](../../../../Engine/Src/Assets/TextureArtifact.cpp)以 u32 写入旧格式并直接 cast 回 EALGFormat。[版本常量](../../../../Engine/Inc/Assets/AssetArtifact.h)目前为 importer 2、texture artifact 3。新编码必须有独立的持久化标识与版本；Editor 和 importer 的颜色空间、压缩、默认 HDR／深度等作者意图需要在输入边界解析成物理格式。
- 格式依赖也出现在 [BufferDesc](../../../../Engine/Inc/Render/Buffer.h)、[PSO attachment](../../../../Engine/Inc/Render/GraphicsPipelineStateObject.h)、[DX12 PSO 构造](../../../../Engine/Src/RHI/DX12/D3DPipelineDesc.cpp)、[图像捕获](../../../../Engine/Inc/Render/ImageCapture/ImageCaptureTypes.h)以及 PNG／DDS 编码器。这里迁移它们的**格式参数**，其他 buffer、PSO、sampler 的兼容接口另行审计。

## 实施顺序

1. 用 [格式清单脚本](../../../../Test/InventoryRhiFormats.py)和调用搜索列出每个仍消费的旧值、上下文及去向。分别登记 typed 对应值、作者预设、仅 backend 的 typeless／plane 视图、明确不支持的值。对深度、sRGB/UAV 和 block-compressed 格式固定基线，避免简单的整数强转。
2. 先更新 [importer](../../../../Engine/Src/Assets/TextureImporter.cpp)、源资产文档／导入设置、Editor、反射、工具及各调用方。为 artifact 定义有界的稳定 wire ID 和读写映射；递增 artifact／importer 版本，核对 [cook key 与包记录](../../../../Engine/Src/BuildPipeline/CookPipeline.cpp)。有源纹理重导、重建 DDC 和包。仅剩旧二进制且仍需保留的内容，选择离线解码并转存；缺信息或无法表示的格式进入有路径和旧值的拒绝清单。
3. 把 CPU channel/byte 查询和 DX12 格式解析切至 `RHI::EPixelFormat`、`FormatInfo` 及显式 view 规则。检查 reflection、脚本字符串、第三方调用及测试后删除[旧枚举定义](../../../../Engine/Inc/Render/AlgFormat.h)、转换与反向转换。历史 ordinal 对照冻结在离线 fixture，替换原先要求生产代码保持旧序号的断言。

## Acceptance Criteria

- 对仍支持的格式验证 wire ID 往返、typed ↔ native 映射、aspect/view、sRGB、BC 行／切片 pitch、所有 mip 和像素内容；拒绝未知 ID、过期 schema 与设备不支持的组合。新旧包不得因枚举数值碰巧相同而误读。已迁移内容有重导或离线转换记录。
- 覆盖 [RhiFormatTypesSmoke](../../../../Test/RhiFormatTypesSmoke.cpp)、[RhiFormatDx12Smoke](../../../../Test/RhiFormatDx12Smoke.cpp) 和原 [RhiLegacyFormatSmoke](../../../../Test/RhiLegacyFormatSmoke.cpp) 的语义。将 `RhiValidation --case FORMAT-LEGACY` 中的 GPU／历史纹理对照迁至新契约；额外检查 typed buffer view、PSO color/depth 和 PNG／DDS 读回。仅将实际运行过的设备能力列为通过。
- `build-debug`、新包启动、代表性画面／读回通过；Engine、Editor、Player、Tools 和新生成的反射代码对旧枚举与桥的有效引用归零。核对失效缓存和未能重建的外部资产后更新 [progress.md](progress.md)。
