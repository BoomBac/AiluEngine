# M7 TextureCreationMap

2026-11-01，T7.1 实施前源码审计。本文记录创建边界和兼容事实，不代表 GPU 验收；结果以 `progress.md` 为准。

## 创建、拥有权与 native allocation

| 上层入口 / 实际使用者 | 调用链与物理事实 | M7 接缝 |
| --- | --- | --- |
| `Texture2D::Create(TextureDesc)` / 尺寸重载；PNG/HDR/DDS parser、FontAtlasCache、ColorPicker、ResourceMgr 默认图 | `AdoptGpuResource(new D3DTexture2D)`；构造 CPU mip 数据，Apply/UploadImpl 创建 DEFAULT texture；上传缓冲交给 context 跟踪 | resolved format + 绝对大小 + 显式 mip + sampled/copy/storage 转统一 factory；CPU 可读不变成 heap 类型 |
| `Assets::CreateTextureFromArtifact` | artifact 的旧枚举、尺寸、mip、array、linear/readable/random-access 回写旧 DTO，SetImportedPixelData 保留实际 subresource 字节；Apply 才上传 | 保持磁盘布局/序数及 sampling metadata；必须精确保留合法的部分 mip chain |
| `CubeMap::Create`；PngParser cubemap | `AdoptGpuResource(new D3DCubeMap)`；CPU 六面数据；native 2D、6 layers、每面 mip | cube-compatible 2D array；不是新 native resource dimension；View 重载留 M9 |
| `Texture3D::Create`；VolumetricFog、VolumetricClouds、VoxelGI/GpuTerrain 等 | `D3DTexture3D` 的 DEFAULT texture；native depth 是 W，不是 array layers；CPU 逐 mip 紧密数据/上传 footprint | 独立 depth 与 array_layers=1，上传/读回以 backend footprint 为准 |
| `RenderTexture::Create` 2D/array/cube/cube-array 与 DTO 重载 | `D3DRenderTexture` 在 Create 内立即 Apply；统一 DEFAULT texture；旧 native creation 始终 Texture2D、sample=1；depth 用 typeless resource/typed DSV+SRV | 保留 attachment/sampling 包装与现有 descriptor ownership，仅合并物理分配 |
| `RenderGraph::CreateResource` → Prepare/FrameResourceManager::AllocTexture | DAG 保存旧 DTO；target flags 决定 RenderTexture，非 target 的 2D/3D 决定对应 asset wrapper；THashableResourcePool 存 Ref owner | physical canonical key + lease 时刷新 authoring/attachment；不改变 DAG 算法 |
| `RenderTexture::GetTempRT` | 独立于 FrameResourceManager 的 RenderTexturePool；旧实现以压缩 hash 查找，只有 available 检查 | 必须补完整 physical equality 和 release→最终 submit→完成 Fence 的复用边界 |
| `RenderGraph::Import(GpuResource*)` | 非拥有 raw pointer；不 Allocate/Free 外部资源，真实 owner 必须活过 graph execute/命令引用期；Export 返回原对象 | 不通过 owned texture factory 重新分配 external image；保持 ResourceRegistry/命令 Fence |
| `D3DSwapchainTexture` | DXGI GetBuffer，自己的 ComPtr vector；RTV 由 swapchain 管理，RegisterWindowBackBuffer 只发布访问；Resize 释放旧引用后 GetBuffer，新版本 ResetStateId + PRESENT 注册 | external native resource，不调用 CreateCommittedResource；保持 COMMON/PRESENT 初始/最终状态 |

`GpuResourceRegistry` 的 handle/generation、AdoptGpuResource custom deleter、native command references、descriptor Fence 退役继续是唯一已有生命周期系统。
统一 factory 不创建第二套注册表，也不接管外部图像。

## 生产调用族清单

以下是 `Engine/Src`、`Editor/Src` 中旧 TextureDesc 或四类创建入口的实际源码族；ImageCaptureTextureDesc 的同名匹配不算物理创建：

- 导入/默认资源：`Assets/TextureArtifact.cpp`，`Framework/Parser/{DDSParser,HDRParser,PngParser}.cpp`，
  `Framework/Common/{ResourceMgr,EngineRuntime}.cpp`。
- 持久渲染资源：`Render/{Environment,Renderer,ShadowSystem,RenderPipeline}.cpp`，`Scene/{Component,RenderSystem}.cpp`，
  `Render/Denoiser/OIDN/OidnGpuDenoiser.cpp`，`RHI/DX12/DXRSample.cpp`。
- Feature/RG 请求：`Render/Features/{AutoExposurePass,BloomPass,CommonPasses,DDGI,DepthOfFieldPass,GpuTerrain,MiscPasses,PostprocessStack,
  RayTraceGI,RTXDI,SSAO,StreamlineSrPass,SurfelGI,TemporalAA,ToneMappingPass,VolumetricClouds,VolumetricFog,VoxelGI}.cpp`。
- UI/Editor：`UI/{ColorPicker,FontAtlasCache,UIRenderer,Widget}.cpp`，`Editor/Animation/AssetPreviewViewport3D.cpp`，
  `Editor/Editors/Widget/WidgetEditor.cpp`，`Editor/Render/{AssetPreviewGenerator,EditorDebugFeature,PickPass}.cpp`，`Editor/Widgets/RenderView.cpp`。
- 资源/传输入口：`Render/{Texture,FrameResource,CommandBuffer}.cpp`，`Render/RenderGraph/RenderGraph.cpp`，`RHI/DX12/{D3DTexture,D3DSwapchain}.cpp`。

## sentinel 与设计稿冲突

| 事实 | 迁移约束 |
| --- | --- |
| 旧 TextureDesc 默认 `_array_size=0`；普通 2D 不读取它；Cube 固定六面；2DArray/CubeArray 用显式数量 | 普通 2D 规范为一层、Cube 规范为六层；真实 array 的零层应报错，不猜测用户意图 |
| `_mip_num=0` 显式生产写入：VolumetricFog 两处 Texture3D、RTXDI 和 DXRSample 的 Texture2D | 两类旧构造将 `<=1` 解释为一层；不能照草案把零直接变 full chain |
| CubeArray Create 写 `_mip_num=0`，D3DRenderTexture Upload 又强制一层 | legacy adapter 显式保留一层；新 RHI 允许设备合法的显式 mip chain，但旧 wrapper 能力边界需独立说明 |
| 旧普通 2D/3D 把所有 `>1` 的请求展开 full chain，artifact 可包含部分 chain | exact mip 是物理契约；导入必须保留实际 chain，不继续以布尔处理所有大于一的数量 |
| 旧 RT 构造直接保存 `_mip_num`，无一般 max(1)；除 CubeArray 外零 mip 没有显式生产调用者 | 不把零 native mip 自动语义当作已有合法 View 行为；规范化时显式一层并记录修复 |
| `_fixed_size/_scale_w/_scale_h` 仅在 Texture.h 定义、GraphViz 显示中读取；无相对尺寸计算或 scale 赋值调用 | legacy DTO 一律以实际 width/height 解释；新 RelativeExtentDesc 在 RG 层显式计算，不能把 default flags=0 的普通纹理误当缩放 |
| 相对大小已有 Renderer 根据 camera/output 尺寸逐帧重建绝对 desc 的调用 | 新 helper 兼容现有绝对入口，resize 仍经过安全帧边界与原 FrameResourceManager Fence |
| `_load/_store/_clear_*` 混在旧 DTO；RenderTexture 构造复制；CommandBuffer 使用 `_load_action` 默认及每次 access override | 新物理 Desc 不含这些字段；Attachment DTO 是上层语义；旧适配与 pass 的最终清理留 M14/M15 |
| 旧 temp pool hash 使用 12-bit width/height、5-bit format、mip bool 和 load/store | 不足以表达完整物理身份；全量 canonical hash 后还必须比较完整 key，Clear/LoadStore 不进入物理 key |

## sRGB、CPU 可读与颜色写入

- Texture2D/3D 的 `_is_srgb = !initializer._is_linear && !initializer._is_random_access` 是旧 authoring 策略；
  CubeMap 构造却赋 `_is_srgb=linear`；RenderTexture 只识别 RGBA8-sRGB。它们不能用相同反转规则机械替换。
- `Texture::sRGB(bool)` 可修改；TextureArtifact 构建持久化 `_is_linear=!texture.sRGB()`，导入再回写。
  M7 需让 resolved physical format 与该策略协调，同时保留资产可写 authoring 状态和旧数据兼容。
- `_is_readble` 表示 CPU 数据保留策略；普通 DEFAULT GPU texture 依旧通过 upload buffer 传输，ReadBack 走 copy + completion Fence。
- 旧 Texture2D/CubeMap/Texture3D `SetPixel` 按 `sizeof(Color)` 写 float4，而目的步长按格式字节数；SetPixel32 转成 float4 再调用。
  非 float4 格式可能覆盖相邻像素/越界。M7 必须按明确受支持的 CPU 格式打包或先拒绝，不把 GPU 可创建等同可 CPU 写色。
- SetPixelData/ImportedPixelData 是原始字节路径；BC 数据必须走 block footprint/imported subresources，不能按普通每像素字节推断。

## 适用验证入口（审计时未运行 M7）

| 验收 | 可复用现有入口 / 缺口 |
| --- | --- |
| TEX-01..06 | 新纯类型与 native factory smoke；既有 RhiFormatDx12Smoke 可参考实际 caps/四种 depth typeless/typed 映射，不替代 M7 Desc 测试 |
| TEX-07 copy/readback | RhiValidation RG-UAV 的 63×33 全像素独立 oracle、FORMAT-LEGACY 的13个artifact/59 mip/BC depth支持；还需新 MSAA resolve 与多维 footprint |
| TEX-08 resize | RESIZE-CHURN 两种奇数尺寸、原生 backbuffer 尺寸与图像；新 RelativeExtentDesc 需专门尺寸/resize 检查 |
| TEX-09 import | RG-IMPORT 验证 Export 保持原 owner、同图 sampled/storage/copy；RESIZE-CHURN 验证 swapchain；不声明不存在的泛型 external import state API |
| TEX-10 pool/fence | RhiResourcePoolSmoke texture-pool 强 hash collision / active lease；FRAME-POOL 的真实 QueueGate + submitted/completed Fence；旧 temp pool 需新增真实用例 |
| M0 黄金图/性能 | RunRhiEditorBaseline.ps1 + AnalyzeRhiPerformance.py；PERF-COMPUTE/PERF-RESIZE；CompareRhiPerformance.py 使用冻结 M0 performance-summary.json |
| 实际多线程 DXR | 复用 M6 run-dxr-multithread.ps1 与 Test/AnalyzeRhiDxrState.py；改为新M7输出/runtime目录，不能直接复用硬编码M6 runner后宣称M7 |

M6 原始最终证据为 `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M6/2026-11-01/validation-summary.json` 与 `formal-abi/`。
M7 必须使用新鲜 F 盘目录和实际当前二进制；D036 仅延期性能 FAIL，功能/owner/Fence/泄漏/无界增长仍是门禁。

## 临时池实施接缝

`RenderTexturePool` 仍拥有原有 Ref/RTHandle；hash 只选桶，候选比较规范 RHI::TextureDesc。
GetTempRT 的每次 lease 刷新 AttachmentDesc/readability/sRGB；Pass 信息不进入物理 key。
Release 记录 GraphicsContext frame；同帧不复用，跨 EndFrame/Present 后捕获最终已提交 CPU Fence，再以 GPU completed 决定复用。
重复 Release/FrameCleanup 不重写待完成边界。ID LUT 使用节点指针，避免 unordered_multimap rehash 使旧 iterator 失效。
新增 `RhiTexturePoolValidation.h` 的 TEXTURE-POOL 用例覆盖强制碰撞、扩容、附件刷新及生产 QueueGate；实际结果由 progress 和 F 盘证据记录。
