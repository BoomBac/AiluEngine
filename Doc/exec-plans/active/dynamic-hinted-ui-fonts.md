# FreeType dynamic hinted UI fonts

## Purpose

为原生 UI 增加按实际字号和目标像素比例动态生成的 FreeType hinted 灰度字形图集，改善 B1 编辑器
10.5–14px 文本的清晰度、笔画一致性和 DPI 适配。保留现有 bitmap/MSDF 字体路径及旧主题兼容。

目标是稳定、清晰的小字号 UI；不将“换成位图”或“接入 FreeType”本身视为视觉验收通过。

## Scope / Non-goals

### Scope

- Engine 运行时 FreeType 依赖、TTF face、字号缓存、hinting、按需字形生成和图集上传。
- 测量、布局、绘制、输入框光标/选择/命中使用一致的字体实例和 metrics。
- B1 body / emphasis / monospace 三种角色的动态字体配置和事务式主题切换。
- 主窗口与浮动窗口的有效像素比例、DPI 改变通知及相关缓存失效。
- 原比例/放大截图、像素位置、DPI、缓存增长、主题切换和销毁回归。

### Non-goals

- 不接入 DirectWrite、Skia、浏览器运行时或 LCD/ClearType 三通道合成。
- 不承诺与 Chrome 逐像素一致；当前浏览器参考包含 RGB 子像素抗锯齿，灰度路径没有该能力。
- 不替换 ImGui 字体系统，不删除现有 bitmap/MSDF 资产或修改其他主题的默认行为。
- 不在本任务实现完整 Unicode shaping、双向排版、字体 fallback 链或 HarfBuzz 集成。
  先验证现有 ASCII 合约；新内部缓存使用 glyph index，不再扩大 `char` 键的限制。
- 首版不做 atlas 压缩、重排、LRU 淘汰、异步栅格化或逐帧重绘整个 UI。
- 不将本计划的完成等同于 B1 外观 ExecPlan 的整体完成。

## Architecture constraints

1. 实现事实来自源码；开工读取 `Doc/architecture/index.md`，随后只读相关文档：
   `ui-layout.md`、`texture-sampling.md`、`threading.md`、`runtime-lifecycle.md`；涉及底层上传时再读 `rhi-dx12.md`。
2. Engine 不依赖 Editor。字体缓存位于 Engine；主题选择和 B1 资源路径位于 Editor。
3. 不新增独立全局单例。M1 确认并记录 owner，优先由现有 UI 生命周期对象持有字体缓存服务；
   face/字号数据与使用它们的布局、图集纹理保持明确的强引用关系。
4. FreeType library/face 的创建、使用、销毁首版限定在约定线程；不得从共享 face 并发栅格化。
   UI 构建阶段只生成 CPU 数据/登记请求，GPU 上传走现有提交和同步路径。
5. 顺序必须保证：停止请求与提交、销毁持有字体的 UI/布局缓存、按 GPU fence 退役纹理、再销毁其依赖。
   实际 shutdown 顺序在 M1 追踪后确定，不凭类型名假定安全。
6. 字号保留小数精度；明确逻辑单位、实际 em 像素、DPI 与变换的关系，避免 OS/DPI/UI scale 重复乘算。
7. 新图集固定页尺寸、只追加、不重排；增加页不改变既有 glyph 的页号/UV。首版设资源上限，
   达到上限必须有明确失败/回退行为和诊断，不覆盖在途页。
8. glyph metrics/UV 可用、CPU 页脏、GPU 上传完成是不同状态；不得发布未初始化纹理或永久缓存缺字结果。
9. 图集线性数据、无 mipmap。首版可使用白色 RGB + coverage alpha 的 RGBA8，复用 bitmap shader；
   R8 是可选后续优化，不为节省通道而扩大首版 RHI 改动。
10. 保留现有 dirty changes、布局和配置。反射字段只修改源 header，经正常生成流程更新 generated 文件。
11. 新增/修改代码按用户要求控制在 120 列，遵循命名规则，不格式化未触及代码。

## Baseline / evidence

以下为 2026-10-30 计划建立时的源码检查结果，实施前需再次核对：

- `Render::Font` 当前用 `_size`、`_char_list`、`_pages` 保存一套固定字形/图集，字符键为 `char`。
- `LayoutText` 区分 bitmap 和 MSDF metrics；动态字体不能简单覆写同一个 Font 的字号与字符表。
- `TextRenderer::AppendTextLayout` 按 `font->_pages[g._page]` 绑定图集，布局当前没有独立字号缓存的页归属。
- `Text` 缓存包含 font identity / family revision / font size；还需检查 InputBlock、表格、树、按钮等直接调用。
- `UIManager::SetFonts` 管理三种角色并使主题字体变化失效；`EditorTheme.cpp` 当前加载 atlas/metrics URI。
- `Texture2D` 有 `SetPixelData` 和 DX12 上传实现，但尚未证明适合安全地更新在途动态 atlas。
- 当前搜索未发现从逐窗口 DPI 到原生 UI 字体的完整合约；D3DContext 的桌面 DPI 查询不能代替该合约。
- 当前 Engine CMake 未发现运行时 FreeType 接入；离线 msdf 工具和 Python FreeType 不等于运行时依赖已满足。

离线证据目录（保留原位置，不覆盖）：

`F:/AiluEngine/TestArtifacts/FontRasterComparison_20261029_01/`

- `compare.py`、`manifest.json`：同一 TTF、em size、基线、颜色和 advance 的 CPU MSDF/FreeType 对照。
- `comparison_1x.png`、`comparison_5x.png`、`phases_1x.png`：10.5px 下 hinted 灰度笔画更扎实；
  无 hinting 灰度也偏弱，不能把差异全部归因于纹理格式。
- `browser_reference.html`、`browser_1x.png`、`browser_comparison_5x.png`、`browser_manifest.json`：
  Chrome 实拍及实际字体确认；不代表引擎 GPU/缓存/窗口输出已通过。
- 离线 FreeType 在栅格化前应用小数位置；这不等价于将一张已烘焙位图用双线性过滤平移。
- 现有 64px、pxRange=8 MSDF 在 10.5px 时屏幕 range 为 1.3125；这是风险线索，不能单独证明全部根因。

## Relevant files

| Area | Files / entry points |
| --- | --- |
| Dependency | `Engine/CMakeLists.txt`、现有外部包/部署约定；依赖版本及许可需固定 |
| Font data/layout | `Engine/Inc/Render/Font.h`、`Engine/Src/Render/Font.cpp` |
| New implementation | 建议 `Engine/Inc/Render/FontRasterCache.h`、`Engine/Src/Render/FontRasterCache.cpp`，名称由 M1 确认 |
| UI owner | `Engine/Inc/UI/UIFramework.h`、`Engine/Src/UI/UIFramework.cpp` |
| Text drawing | `Engine/Inc/UI/TextRenderer.h`、`Engine/Src/UI/TextRenderer.cpp` |
| Layout/input caches | `Engine/Inc/UI/Basic.h`、`Engine/Src/UI/Basic.cpp`；所有 TextRenderer 测量/绘制调用点 |
| UI submission/cache | `Engine/Inc/UI/UIRenderer.h`、`Engine/Src/UI/UIRenderer.cpp`、`Widget.*`、`DrawerBlock.*` |
| GPU resources | `Engine/Inc/Render/Texture.h`、`Engine/Src/Render/Texture.cpp`、`Engine/Src/RHI/DX12/D3DTexture.cpp`、既有 upload/fence 队列 |
| Shaders | `Engine/Res/Shaders/hlsl/default_text.hlsl`、`ui_cache_text.hlsl`；首选复用现有 bitmap 分支 |
| Theme | `Editor/Inc/Common/EditorStyle.h`、`Editor/Src/Widgets/EditorTheme.cpp`、`Editor/Res/UI/EditorStyle_B1*.json` |
| Font assets | `Editor/Res/Fonts/IBMPlexSans*`、`Editor/Res/Fonts/IBMPlexMono`，复用已固定来源的 TTF/license |
| DPI | `Engine/Inc/Framework/Common/Window.h`、`Engine/Inc/Platform/WinWindow.h`、`Engine/Src/Platform/WinWindow.cpp`、UI/Widget host |
| Tests/docs | 现有 `Test` 字体/UI smoke 与 Editor acceptance；`Doc/architecture/ui-layout.md` |

## Current milestone

M4 — Per-window DPI and final acceptance。状态：IN PROGRESS（部分完成）。
M3 已完成 GPU 上传、缓存合成、B1 动态字体和 100% 原生窗口 capture/视觉检查。M4 已接入
per-window content-scale 合约并完成 1.25/1.5 受控比例缓存/布局/命中验证；真实 125%/150%
显示器、跨屏以及完整 UI 几何缩放尚未验收。

## Milestones

### M1 — Runtime foundation and contracts

- 追踪 UI/font/resource 初始化与销毁、主/渲染线程边界、现有上传 API 的重复更新语义。
- 确定 face、字号缓存和图集页 owner；区分字体 family revision、metrics revision、页上传 revision。
- 定义缓存键：face identity/revision、26.6 精度的实际 em 像素、hinting/渲染设置；
  glyph 缓存使用 glyph index。确定有界的子像素 phase 或像素对齐策略及对应 cache key。
- 定义 logical metrics 与物理位图尺寸的转换，分别处理正常 2D UI 和任意缩放/旋转文本。
- 接入固定版本 FreeType 和许可，验证 Engine/Editor/Player 所需依赖部署，不修改第三方源码。
- 最小验证：加载本地 Regular/SemiBold/Mono，检查 10.5px 不被取整为 11px、metrics/空格有效，失败加载可回滚。
- 完成条件：上述决定写入本计划，最小依赖/生命周期 smoke 和 `build-debug` 通过。

### M2 — Dynamic atlas and text layout at 100%

- 按实际使用字符生成 hinted 灰度位图；对照 Native 和 Auto Light 后选定默认值并记录原因。
- 实现 append-only atlas packing、边缘留白、固定 UV、多页、脏页及资源上限行为。
- 布局结果关联实际字号实例/图集页，防止主题切换后裸指针或页号指向另一套 atlas。
- 测量和绘制共用 metrics；沿用同一 advance/kerning 规则，不对每个 glyph advance 机械取整。
- 调整 Text/输入框等缓存键；新增字形不得无条件递增整个 family revision 导致所有布局重建。
- 明确物理基线、glyph bitmap origin 和小数 phase；不得靠四边形双线性平移冒充按 phase 栅格化。
- 最小验证：相同字号命中不重复栅格化，不同字号分离；强制多页后旧 UV 稳定；
  空串、空格、缺字回退、资源上限、主题引用替换及布局尺寸/光标一致性。
- 完成条件：CPU/cache/layout 验证和 `build-debug` 通过；此阶段不声明 GPU 视觉通过。

### M3 — GPU upload, cache composition and B1 integration

- 在现有同步点提交脏页；若既有上传会重建资源或覆盖在途内存，使用版本化页/延迟退役，
  或最小补充安全更新 API。禁止把 `SetPixelData` 当作已证明安全的实时更新接口。
- 处理新图集尚未就绪的重试与缓存失效；相关 widget texture cache 在上传可见后重绘。
- 复用 bitmap shader 和灰度 alpha 合成；保持 linear/no-mip，检查透明缓存前后是否有二次过滤或 alpha 错误。
- 新主题配置指定 TTF/mode/hinting；三种角色全部加载成功后一起提交，失败保留原主题/font family。
- 保留旧 atlas/MSDF 配置、序列化兼容与原默认字体回退，正常 codegen 更新反射结果。
- B1 开启动态字体；其他主题保持既有选择。检查 text/direct-draw/表格/树/按钮/input 全路径。
- 最小验证：持续追加字形、跨页、隐藏窗口再显示、主题往返、透明浮层、输入选择/命中、干净退出；
  无重复栅格化/无脏页的稳定帧不重复上传，记录 atlas 内存与上传字节而非无证据宣称性能提升。
- 完成条件：`build-debug`、相关 smoke、100% Editor 原比例 capture/分析/实际视觉检查分别有证据。

### M4 — Per-window DPI and final acceptance

- 先确认当前进程 DPI awareness、窗口尺寸单位、鼠标坐标和 RT 尺寸，决定统一换算入口。
- 将 host 的有效像素比例带入测量与绘制，不用全局单一 DPI 覆盖多窗口。
- 响应 DPI/用户缩放改变：重新选择字号实例，使相关 layout/paint/texture cache 失效；
  不能只改变 atlas 清晰度而让布局、光标和鼠标命中仍使用旧比例。
- 验证 100%/125%/150%，10.5/12/14px，主窗口/浮动窗口跨屏与恢复；没有对应显示器时，
  受控比例测试和真实跨屏验收分开记录，后者保持待验收。
- 保留 MSDF 用于明确选择的缩放/变换场景，不在本任务强制统一所有文本后端。
- 完成条件：完整验证矩阵、已知限制与资源预算记录；更新长期 architecture，检查 diff 后将计划移至 completed。

## Progress

- [x] 2026-10-30：编写计划，登记源码入口和已有离线证据。
- [x] M1：依赖、ownership、线程/坐标/缓存合约与最小验证。
- [x] M2：动态图集和 100% 文本布局（CPU/cache/layout，不含 GPU）。
- [x] M3：GPU 上传、UI 缓存、B1 集成与 100% 视觉验收。
- [ ] M4：逐窗口 DPI、最终回归和 architecture 更新（content-scale 合约与受控比例已完成；真实 DPI/几何缩放待完成）。

每个 milestone 完成实现、对应验证、计划更新和 git diff 检查后，才进入下一阶段。

## Decision Log

- 2026-10-30 M4：当前 Editor/Player 没有 manifest/API DPI awareness，`GetDpiForWindow` 在现有
  DPI-unaware 进程仍是 96；直接启用 per-monitor awareness 会让全部 UI 布局留在旧物理坐标。
  因此先增加 `Window::GetContentScale()`（WinWindow 查询 `GetDpiForWindow`，Debug 可通过
  `editor.content_scale` 覆盖），Widget 从所属窗口取值，`Text`/`InputBlock`/`UITableElement`
  的测量、绘制、caret 和 hit test 使用同一个 ratio；ratio 变化使 layout/paint 失效并重选字号实例。
- 2026-10-30 M4：不启用进程 DPI awareness、不引入第二次全局缩放。完整 UI 几何缩放需要把
  EditorLayer/DockManager/Widget cache 的窗口与缓存坐标统一改成逻辑单位，超出本次字体任务的
  安全范围；完成前 125%/150% 只做受控 ratio 验证，不宣称真实 DPI 视觉通过。
- 2026-10-30 M3：`FontAtlasCache` 按页发布不可变 `Texture2D`，不在已发布纹理上重复 `SetPixelData`。
  UI `Update` 的固定同步点提交脏页；新纹理可见前 `Resolve` 返回空并由绘制缓存跳过，发布后统一
  `InvalidatePaint` 重绘。`DrawerBlock`/frame block 强引用实际绑定纹理，旧版本沿 GPU resource
  registry 的 fence 退役。缓存键增加 size 实例身份保护，避免回收地址继承旧页 revision。
- 2026-10-30 M3：当前 `EditorStyle_Light/B1Light` 与 `EditorStyle/B1Dark` 是同一套 B1 资源的不同副本；
  四个文件均显式写入 `dynamic_hinted` + AutoLight + 三个 TTF。自定义/旧主题仍可用 `_ui_font_mode="atlas"`
  保留 atlas/MSDF，比较 capture 即通过临时 atlas style 完成。主题三角色全部成功后才提交字体引用。
- 2026-10-30 M3：验收 fixture 增加透明/不透明模式与输入命中、选区、光标统计；`InputBlock` 在首次
  arrange 前不计算 cursor offset，保留待重算标记，避免启动时误报 content rect 过小。
- 2026-10-30 M3：原生窗口 1600x1000、DPI 96 下 10 个字号实例/10 页初始占 10 MiB CPU + 10 MiB
  published，25 次 1 MiB 上传；稳定帧不重复上传。增量 ASCII 增加 365 glyph/6 次上传，128px
  stress 增至 13 页/34 次上传且无 raster failure。以上是本次窗口/路径的测量，不是通用性能结论。
- 2026-10-30 M3：同字体、同 10.5px、同颜色的 capture 中，hinted 行 ROI 的深色像素 174 vs MSDF 144，
  平均 ink 亮度 140.6 vs 152.7，最低亮度 37.1 vs 56.1；8x 最近邻图显示笔画更实。该统计只说明
  本次 10.5px 输出，不替代其他字号/DPI 验收。
- 2026-10-30 M2：默认 AutoLight（显式 FORCE_AUTOHINT + TARGET_LIGHT），Native 保留可选。
  `hinting-comparison-2x.png` 为同一 Plex Sans 10.5px 实际 CPU atlas 输出；两者均可读，AutoLight
  保留纵向 hinting 与较接近原轮廓的横向形状。按 FreeType lsb/rsb delta 计算 advance，不额外逐 glyph 取整。
  该选择待 M3 引擎输出审查，不以 CPU 图证明 GPU 视觉验收。
- 2026-10-30 M2：512² RGBA8 白色 RGB + coverage alpha、1px 边缘留白、append-only shelf packing，
  上限 8 pages/size、4096 glyphs/size、128MiB CPU atlas/library。超限明确抛错，不覆盖旧页，不缓存失败 glyph。
- 2026-10-30 M2：layout 强引用 FontRasterSize，glyph 保存固定 page/UV 和最小 page revision。
  Text/input 的动态 caret、selection、hit-test 读取完整布局的 caret positions；glyph append 不递增 family revision。
  支持基本 UTF-8 decode/缺字问号替代，但仍不提供 shaping/bidi/fallback chain；验收合约先限 ASCII。

- 2026-10-30 M1：UIManager 持有 FontRasterCache；face/size 强引用源字节与 FreeType library，字号实例独占 native face。
  创建、使用、销毁限 UI owner thread；跨线程调用在 native 调用前拒绝，销毁有 Debug affinity assert。
- 2026-10-30 M1：FreeType 2.13.3 静态链接到 Engine，archive SHA256 固定；不新增运行时 DLL。
  原始 FTL/license/notice 随 Engine resource、Editor/Test/Player staging 部署，并纳入严格包支持文件清单。
- 2026-10-30 M1：face key = canonical path + 显式 source revision；size key = face + em pixels 26.6 + hinting。
  逻辑字号乘 host effective pixel ratio 一次，FreeType 使用 72dpi；logical metrics 为 physical metrics / ratio。
  上限：64 faces、32 sizes/face、32MiB/source；异常在 publish 前抛出，旧引用保留。
- 2026-10-30 M1：首版使用 phase=0 的物理像素对齐，基线和 bitmap origin 对齐，保留 pen/kerning 精度；
  不把 bitmap 的双线性平移当 phase rasterization。任意变换场景仍允许显式选择 MSDF，不自动按字号切换。
- 2026-10-30 M1：SetPixelData 只写 CPU，DX12 UploadImpl 每次创建资源和 descriptor，禁止直接重复更新 live atlas。
  M3 采用不可变纹理版本发布并沿已有 resource registry / submit fence 退役；需进一步验证 draw cache 的强引用。
  glyph metrics、CPU page revision、GPU-ready upload revision 独立，新增 glyph 不改变 font-family revision。

- 2026-10-30：采用 FreeType hinted 灰度动态图集；DirectWrite/LCD 不在范围内。
- 2026-10-30：保留 MSDF/旧 bitmap；由显式字体配置选择，不根据一个固定字号阈值隐式切换布局后端。
- 2026-10-30：以固定尺寸追加页避免 UV 重排；首版不做 LRU，但必须有资源预算和耗尽行为。
- 2026-10-30：先完成 100% 闭环，再实现逐窗口 DPI；DPI 完成前不得将整个计划标为完成。
- 2026-10-30：`Doc/exec-plans/TEMPLATE.md` 不存在，文件名搜索也未发现替代模板；按 AGENTS.md 的必需章节编写。

## Surprises & Discoveries

- 浏览器样例实际使用本地 Plex，但包含 RGB 子像素抗锯齿；不能以灰度路径宣称复刻浏览器。
- 离线对照故意共用 MSDF advance，隔离栅格化差异；生产 hinted metrics 可能影响布局，必须单独回归。
- 当前 `GlyphRenderInfo` 的 `_page` 依赖调用者传入的 Font，动态字号页归属需要显式修正。
- 本计划建立时未验证运行时 atlas 更新的 barrier/fence 语义；这是 M1/M3 的必查项。

## Validation

### M4 当前证据（受控比例，非真实 DPI 验收）

- `probe-11/`：同一 1600x1000、DPI 96 原生窗口上通过 `editor.content_scale` 依次覆盖
  1.0 / 1.25 / 1.5 / 1.0，验收脚本共 34 项检查通过；进程正常退出，配置恢复。
- 1.25：size 实例 11→21、页 13→23、glyph 724→957，输入逻辑宽度 144.23→145.10，
  hit index 仍为 11；1.5：size 30、页 32、glyph 1178，宽度 144.34；均无 raster failure，
  `pending_bytes=0`。1.0 恢复后宽度回到 144.23、hit 11；恢复 capture 文本 ROI 与 100% 一致。
- `scale_125` / `scale_150` / `scale_restored` capture 已生成；恢复 capture 与 100% hinted
  capture 的文本 ROI 逐像素一致（0/24840），输入仅 10 个光标闪烁像素不同。受控 ratio
  证明字号实例、layout、caret、hit 和 cache 失效使用同一比例，不证明 Editor 控件几何已缩放。
- `smoke-m4.log` / `smoke-final.log`：FontRasterCacheSmoke 增加 1.25/1.5 ratio 的物理 em、逻辑宽度、
  caret 单调性检查，exit 0；`build-final.log` 对应完整 `build-debug` exit 0。
- `Doc/architecture/ui-layout.md` 已记录 FontRasterCache/FontAtlasCache ownership、不可变页发布、
  atlas 回退和 `Window::GetContentScale()` 合约，并明确当前不启用 per-monitor awareness。
- 未完成：真实 125%/150% 显示器/跨屏/恢复、完整 UI 几何缩放、`WM_DPICHANGED` 响应；
  这些仍是 M4 的阻塞项，不能据此把计划移至 completed。

### M3 证据

目录：`F:/AiluEngine/TestArtifacts/DynamicHintedUIFont_20261030_01/`。

- `probe-11/`：Debug Editor 1600x1000、窗口 DPI 96、自动化 session、driver exit 0、正常关闭
  （`forced_shutdown=false`），`restoration.json` 全部恢复。`EditorDynamicFontAcceptance.py` 的
  M3 路径 25 项检查通过：B1 动态字体、增量 glyph、跨页、稳定帧、主题往返、隐藏/恢复、
  透明浮层、输入选择/命中、非法 TTF 回滚、atlas/MSDF 切换；随后 M4 受控比例检查使总数达到 34。
- `probe-11/run/result.json`：初始 10 个 size、10 页、10 MiB CPU/published、25 次 25 MiB 上传；
  间隔采样 upload_count/bytes 不变。增量 ASCII 后 630 glyph、30 次上传；128px stress 后 13 页、
  724 glyph、34 次上传、0 raster failure。稳定页无重复上传。
- `probe-11/run/b1_light_dynamic`、`stress_128px`、`b1_light_roundtrip`、`hidden_restored`、
  `transparent_overlay`、`msdf_10_5`、`hinted_10_5`：capture transport completed 且已实际查看。
  Light→Dark→Light 后 fixture 文本/输入 ROI 与初始 capture 逐像素一致（`text` 0/24840，
  `input` 0/11200）；隐藏再显示 `text` 0/24840，`input` 仅 10 个光标闪烁像素不同。
- `probe-11/run/font-compare-8x.png` 与 `font-analysis.json`：MSDF/hinted 同字号 ROI 对照；
  10.5px hinted 深色像素 174 vs MSDF 144，平均 ink 140.6 vs 152.7，最低亮度 37.1 vs 56.1，
  视觉上笔画更稳定；该统计只适用于本次 10.5px 输出。
- `Test/FontRasterCacheSmoke.cpp` 专项 CPU smoke 重新运行 exit 0；完整 `build-debug` exit 0。
- 未声称 125%/150%、真实跨屏、全 Unicode shaping 或性能提升通过；这些仍属于 M4/后续范围。

### M2 证据

同一任务证据目录：

- `build-m2-smoke-final.log` / `smoke-m2-complete.log`：exit 0。强制 64² 多页后旧 UV 稳定，100 次命中
  无重复 raster/dirty revision，白色 RGB/coverage/padding 有效；32² 页/共享内存/字形预算明确失败。
- 测量/最终 caret 相等；空串/空白/缺字/多行、phase 0/.25/.5/.75 的物理 origin snap、family/service
  替换后的 layout 强引用全部通过。旧 bitmap/MSDF 分支保留；InputBlock/可选 Text 使用动态 caret 数据。
- `build-m2-verified.log`、`build-m2-complete.log`：完整 Debug 构建 exit 0；git diff/120 列检查通过。
- `native.pgm` / `auto-light.pgm` / `hinting-comparison-2x.png`：CPU 输出对照已查看。
- M2 不声明 GPU upload、透明缓存、Editor 视觉/原生输入或 DPI 验收通过；进入 M3。

### M1 当前证据

目录：`F:/AiluEngine/TestArtifacts/DynamicHintedUIFont_20261030_01/`。

- 固定源 archive 下载/hash、FreeType 静态库构建通过。
- `build-m1-smoke.log` / `smoke-m1.log`：FontRasterCacheSmoke 构建/运行 exit 0。
  三角色 x Native/AutoLight、672/64 em、有效 metrics/space、缓存命中、失败回滚、source revision、
  错线程拒绝、size budget、20 轮析构及 service 析构后 retained references 均通过。
- `build-m1-final.log`：UIManager/许可接入后的完整 Debug 构建 exit 0。
- `build-m1-player.log`：Player 独立构建 exit 0；Editor/Test/Player 运行目录均包含 FreeType 原始许可与 notice。
  未新增 DLL；静态依赖在 Engine 与 standalone CPU smoke 中链接。`smoke-m1-final.log` exit 0。
- M1 diff 检查通过（未格式化无关代码）。M1 gate 完成，进入 M2。
- CPU smoke 不等同于 GPU、Editor 视觉、输入或 DPI 验收。详细 trace 见
  [M1 evidence](dynamic-hinted-ui-fonts-m1-evidence.md)。

### Evidence rules

- 新产物统一写入 `F:/AiluEngine/TestArtifacts/DynamicHintedUIFont_<date>_<run>/`，保留源码/二进制与参数 manifest。
- 默认构建仅使用 `cmake --build --preset build-debug`，不使用 `build-develop`。
- 源码检查、Debug 构建、自动化测试、capture transport、图像/数值分析、实际视觉验收分别记录。
- 运行时图像验收使用 `.agents/skills/ailu-render-frame-validation/SKILL.md`。
- 保存并在 finally 恢复 `Editor/dock_layout.json`、可执行目录配置、主题/场景状态；不覆盖既有证据。
- 日志只记失败 target、关键错误与处理结果，不将整段构建日志复制入本计划。

### Required matrix

| Dimension | Required coverage |
| --- | --- |
| Faces | Plex Sans Regular / SemiBold / Mono；旧字体回退 |
| Sizes / positions | 10.5/12/14 logical px；X phase 0/.25/.5/.75；垂直居中和滚动后基线 |
| DPI | 100%/125%/150%；逐窗口、跨屏、恢复；说明逻辑 px 与实际 em px |
| Text behavior | 测量、截断、换行、输入光标/选择/命中；空格/缺字；明确现有 Unicode 限制 |
| Atlas / GPU | 命中、增量新增、多页、预算耗尽、上传延迟、旧 UV/纹理引用稳定、退出无在途释放 |
| UI cache | geometry/transparent texture cache、隐藏后显示、主题往返；无脏数据不重复上传 |
| Visual | 同字体/字号/颜色 MSDF vs hinted engine capture；原比例+最近邻放大；Chrome 仅参照 |
| Compatibility | 旧主题缺字段、非法 TTF 回滚、三角色切换、反射生成、Player 部署 |

动态模式验收应看到 10.5px 笔画较当前 MSDF 更稳定且可读，无新增布局/输入/缓存错误；
不能只依据覆盖率峰值或“更黑”判定更好。没有固定场景/窗口/比例的 FPS 不作性能结论。

## Outcomes

M1 已完成：固定版 FreeType、CPU face/size 服务、UIManager owner、专项测试与 Debug/Player 链接验证。
M2 CPU 动态 atlas/layout 已实现并验证。
M3 已完成：不可变版本页上传、UI 缓存重绘、B1/旧 atlas 双路径、透明浮层与输入命中，以及
100% 原生窗口 capture/视觉检查。M4 已接入 per-window content-scale 合约和受控 1.25/1.5
字号/cache/layout/hit 验证；真实 125%/150% 显示器、跨屏和完整 UI 几何缩放尚未完成，计划保持 active。
