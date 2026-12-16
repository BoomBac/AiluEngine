### M3 — UI 公共头依赖治理

#### M3.1 UIRenderer

- 使用既有 `Render/FrameResourceConstants.h`，将 UIRenderer.h 七处 `Render::FrameResourceManager::kFrameResourceSlotCount` 替换为 `Render::FrameConstants::kFrameResourceSlotCount`。基线常量等于 `kFrameCount + 1u`（2+1），不复制数值、不改任何槽索引/时序。
- 七处对应 `_drawer_blocks`、`_window_drawer_blocks`、`WidgetDrawerBlocks::_blocks`、`_gpu_revisions`、`_texture_cache_quads`、`_texture_cache_quad_rects`、`_popup_backdrop_blocks`。删除 FrameResource.h 直接 include，UIRenderer.cpp 显式包含真正使用的帧管理实现。
- `Ailu::UI::DrawerBlock` 只经指针或指针容器被 UIRenderer 引用，前向声明并删除 DrawerBlock.h；调用成员的 CPP/测试/工具显式 include。检查原 `using Render::...` 之前必须有实际 namespace 声明。
- UIRenderer 内 Material/VertexBuffer/IndexBuffer/ConstantBuffer/RenderTexture/Texture/CommandBuffer/ComputeShader 等按实际使用前向声明，RTHandle 和 ComputeShaderKernelId 默认值使用 TextureTypes/CoreType；保留 ImageDrawOptions 的 Matrix、Vector、Color、Rect 和 UIBrush/UIStyles 等真实值类型依赖。`AssetRef<ComputeShader>` 检查模板是否需要完整类型，不凭 shared_ptr 规则类推。
- `Scope<TextRenderer>` 保持现有 out-of-line 析构及构造上下文；若存在内联构造的异常清理完整类型要求，使用原实现端处理，不增加分配。保持 Widget texture cache、GPU revisions、opacity、DPI、draw/submit 顺序不变。

#### M3.2 Basic / UITheme / Font

- `UIStyleId` 目前由 `UI/Style/UITheme.h` 提供（`using UIStyleId = String`）。将唯一别名移动到 `UIStyleBasic.h` 的 `Ailu::UI` namespace，补直接 String 依赖；UITheme.h 继续通过该窄头提供兼容。检查 UIStyles 到 UITheme 的传递关系，不能只删 Basic 的一行 include。
- `Basic.h` 保留 UIButtonStyle、style override、Image residency pin 等实际按值字段定义；主题上下文/主题资源按引用或指针使用时前向声明，UI/Basic.cpp 包含完整 UITheme。不得更改主题 revision 与 style invalidation 行为。
- 新增 `Render/TextLayoutTypes.h`，原样迁移 `Font.h:123–143` 的 `GlyphRenderInfo`、`TextLayoutResult`。显式包含 Vector2f、Vector、Ref 等稳定合同；前向声明 `Ailu::Render::FontRasterSize`（class），不引入 FontRasterCache.h 或 Font.h。
- 保留 Glyph 的字符、位置、尺寸、UV、page、atlas revision、advance 字段，Layout 的 glyph 数组、`Ref<FontRasterSize>`、caret positions、raster pixel ratio、size 及原始默认值。Font.h 引入 TextLayoutTypes，Basic.h 引入窄头，Font/FontRasterLayout/Basic.cpp 及真正访问 raster owner 的实现端补完整依赖。
- 不改变动态字体 size/atlas 的所有权、主题/字体族替换时旧布局保活、排版、caret、UTF-8、DPI 或缓存命中。Basic 的 generated include 仍为最后的依赖 include，核对反射宏行号是否需要 AHT 正常更新。

#### M3 Acceptance Criteria

- [x] UIRenderer 七处槽常量等价；不直接依赖完整 FrameResource/DrawerBlock，新增合同无反向边；完整资源消费者显式 include。
- [x] Basic.h 不直接或经新合同依赖完整 UITheme/Font；UIStyleId/GlyphRenderInfo/TextLayoutResult 各只有一个定义。
- [x] TextRenderer 析构、Ref<FontRasterSize>、UIStyle/Pin 值布局、缓存及绘制协议保持，未新增堆分配/锁；反射输入与生成状态有静态核对记录。

