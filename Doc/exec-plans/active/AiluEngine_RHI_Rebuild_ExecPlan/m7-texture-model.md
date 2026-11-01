# M7 — Texture Resource Descriptor & Native Resource Consolidation

> 状态：PASSED（D060 / D036） | 前置门禁：M6 PASSED | 2026-11-01 验收关闭；M8未启动

## Purpose

统一 Texture 物理资源描述，消除尺寸、Pass、CPU 可读性与 DX12 资源创建的混合职责，在保持 Render 层纹理资产的同时形成可扩展 API。

## Scope

- 新 `RHI::TextureDesc`、`Extent3D`、`ETextureDimension`、`ETextureUsage`。
- RenderGraph 相对尺寸移出物理 Desc；Clear/Load/Store 移至 Attachment 描述。
- DX12 物理 Texture 创建按公共 Desc 统一（2D/3D/array/cube/MSAA），资源内存与格式能力校验。
- 兼容 RenderTexture/Texture2D/Texture3D/CubeMap 上层包装。

## Non-goals

本阶段不全面删除旧 GetView 重载（M9）、不改 RenderGraph DAG（M14）、不重建 Texture Asset Loader 或 RenderPipeline 算法。

## Architecture Constraints

- `TextureDesc::_width/_height/_depth` 需明确 1D/2D/3D 的合法取值，array layers 独立。
- mip 允许 1..full chain，0 作为 Auto 的旧行为在 Adapter 层计算后规范化。
- SampleCount>1 的 MSAA 通常不允许 mip-chain/storage，遵循实际 DX12 API/formatcaps。
- 3D texture 的 array_layers 为 1，Cube 是 2D array view 约束（每 cube 6 layers）。
- Resource pool 的 canonical key 不包含名字/LoadStore/Clear；resource usage 包含物理兼容性；内存 Fence 不动。

## Baseline

`TextureDesc` 同时包含 `_width/_height` 和 `_scale_w/_scale_h` union、深度尺寸 `_depth`、`_mip_num/_array_size`、`_is_readable/_fixed_size/_is_color_target`、Load/Store/Clear；这些同时表示不同系统层次的属性。见 `contracts/resource-view-contract.md`。

## Target Outcome

只有绝对物理资源属性/usage 的 Desc；高层 RG 决定相对大小及 Attachment；DX12 创建统一；不支持的 Format×Usage×MSAA 组合明确报错；原贴图/RT/天空/云/后处理正常。

## Relevant Files

`Render/Texture.h`、`Render/RenderGraph/{RenderGraph.h,*.cpp}`、`RHI/DX12/{D3DTexture.h,D3DResource.h,D3DContext.h}`、`RHI/DX12/{D3DTexture.cpp,D3DContext.cpp}`、`RenderConstants.h`、`contracts/{format-contract.md,resource-view-contract.md}`。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M7**；M6 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T7.1 创建路径和上层逻辑边界审计
1. 找所有 `TextureDesc` 构造和创建语句及 `RenderTexture`/ImportedTexture；列 `TextureCreationMap`，含 mip=0 和 array=0 使用者。
2. 把相对尺寸（`_fixed_size/_scale_w/_scale_h`）转换成 RG/Viewport 层的 `RelativeExtentDesc`；非 RG 创建以明确宽高为准。
3. Load/Store/Clear 放 `RenderPassAttachmentDesc`，避免未来资源池 key 受 Pass 行为影响。

### T7.2 公共 Desc + 校验
1. 设计字段、默认值和明确 Usage Flag（Sampled, Storage, ColorAttachment, DepthStencilAttachment, CopySrc/CopyDst）。
2. `NormalizeTextureDesc` 计算完整 mip 但不修改上层输入；`ValidateTextureDesc` 校验 dims、depth/layers、sample count、format caps、用途冲突。
3. 设计 `TextureCreationResult` 或状态错误诊断；对于错误组合禁止 return null 后静默 fallback。

### T7.3 DX12 资源创建合并
1. 将 2D/3D/RT/Cube 的原生 Create 逻辑收敛到统一 internal factory；Resource/View 创建保持独立（后续 M9）。
2. DX12 Backend 将 logical Desc 映射到 `D3D12_RESOURCE_DESC`/FLAGS；深度 typeless 与 SRV/DSV 兼容只在此处处理。
3. 保持原有 ResourceRegistry、Fence、命名和 DebugLabel；不添加新所有权系统。

### T7.4 逐类迁移与测试
1. 先普通 sampled 2D，再 RTV/DSV，再 Cube/3D/array，再 MSAA 和 Import。每次能编译且可回退。
2. 用 RG 资源创建 Adapter 保留原行为，记录待 M14 彻底迁移点。
3. 对旧 Texture Asset sampling 和 mip count 做 A/B 验证。

## Tests / Validation

| ID | 验证 | 预期 |
|---|---|---|
| TEX-01 | 2D 1x1/非 2 次幂 / 4K/超上限 | 合法创建，不合法拒绝 |
| TEX-02 | mip levels 1 / full chain / >full | mips 数正确、非法拒绝 |
| TEX-03 | 3D 与 2DArray/Cube/CubeArray | depth vs layer 语义一致 |
| TEX-04 | RT/DS 与 Shader sampled 同资源 | Usage 与 native flags/format 一致 |
| TEX-05 | UAV storage 与 sRGB/BC/Depth | 格式支持正确拒绝/允许 |
| TEX-06 | MSAA sample_count 1/2/4/8 与 mips | 按 caps 检查有效组合 |
| TEX-07 | Copy/Resolve/Readback 更新 | 行列 pitch、复制内容一致 |
| TEX-08 | RG 窗口相对尺寸和 resize | RG 尺寸计算准确、Fence 安全 |
| TEX-09 | import swapchain/external texture | ownership/initial/final 状态正确 |
| TEX-10 | ResourcePool 同 hash 不同 Desc | 永不误复用，lease 生命周期安全 |

## Acceptance Criteria

- [x] `RHI::TextureDesc` 不包含 Load/Store/Clear/相对尺寸等非物理属性。
- [x] Texture creation factory 统一，TEX-01..10 全部通过；M0 Golden Scene 不回归。
- [x] 旧 API 包装有清晰 Deprecation 与 M14/M15 退役记录。

## Progress

执行者在 `progress.md` 记录 T7.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

已审计：旧2D/3D/Cube authoring约定保持，adapter不重解已resolved format；RT sRGB由完整typed metadata派生。mip0/array0、partial import、CPU颜色格式与pool/Fence决策见progress D053–D059。

## Surprises & Discoveries

某些 SSR/Depth RT 使用 hidden typeless 或特殊 view，不是所有合法 Format 必须能创建全部 Usage。

## Known Follow-ups

M9统一View，M14/M15退役旧DTO/包装字段。旧CubeArray保持1mip；旧CPU CubeMap无block-import入口故明确拒绝BC，native factory不受此旧包装限制。13项性能FAIL与冷启动按D036延期，原值/门限保留。

## Outcomes

实现32cf7973、CPU raw拒绝dab927ab、harness8ad14a75。TEX-01..10、完整Debug/Player编译、336纯类型、native各269/92GPU、13项GBV与593增量、16轮M0黄金图、真实DXR及恢复通过；13项性能按D036延期。

证据：F:/AiluEngine/TestArtifacts/RHI_Rebuild/M7/2026-11-01/validation-summary.json；分版本、失败历史、具体结果和回退边界见progress。仅M7关闭，不进入M8。

## Resume Protocol

`README.md → progress.md → 本文件 → 本文件引用的 contracts → 相关源码`；只执行 `progress.md` 的下一未完成 T7.x。所有 Acceptance Criteria 满足后将 M7 标记 PASSED，才允许进入 M8。
